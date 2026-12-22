// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Signals and wait sets (LLD-02.9 §4.1-§4.5, §4.8).
//
// A SIGNAL holds bits that were raised and not yet taken. A raise hands each bit to one waiter, or
// keeps it. A WAIT SET gathers events from many sources; one thread waits on it, and is woken only
// to make its call again, so it copies its events itself.
//
// A REGISTRATION joins one source to one set. It has two references: the set's, for its place on
// the set's list, and the source's, for its place on the source's. Whoever takes it off a list
// gives that list's back. So a source that is dying finds every registration on its list still
// there, even one whose set has gone; and it is a weak link: neither keeps the other.
//
// A SOURCE is any object with a watch list, under its own lock: `sources` has what its kind gives.
// A post takes the list under that lock and delivers under each set's, never both. A registration
// takes what the source's state is when it goes on its list, so nothing falls between.
//
// Nothing is woken, released or copied to a user under a lock.
#pragma once

#include "../enter.hpp"
#include "../sched/scheduler.hpp"

#include <kaos/abi/calls.h>
#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/status.h>
#include <kaos/abi/structs.h>
#include <kaos/abi/version.h>

namespace kaos::core::wait {

namespace obj = kaos::object;
using sched::Idx;
using sched::kNull;
using sched::ThreadSlot;
using std::uint32_t;
using std::uint64_t;
using std::uint8_t;

inline constexpr uint32_t kMaxWatchers = 8;       // of a source
inline constexpr uint32_t kMaxRegistrations = 63; // of a set
inline constexpr uint32_t kMaxDirectWaiters = 64; // of a signal: what one raise looks at
inline constexpr uint32_t kDrainUnits = 16;       // waiters a step of a signal's end
inline constexpr uint32_t kWaits = 0xFFFF'FFF1;   // not a status: the thread is on a queue

// §3.1.
struct alignas(64) SignalSlot {
	obj::ObjectHeader header;
	uint64_t bits;  // for every direct waiter, its mask & bits == 0
	uint64_t value; // P2, with poison_reason, tl_root and side
	uint64_t poison_reason;
	Idx wq_head; // direct waiters, a FIFO through q_next
	Idx wq_tail;
	uint32_t tl_root;
	uint32_t side;
	Idx watch_head;
	uint8_t watch_count;
	uint8_t mode; // 0: bits
	uint8_t sflags;
	uint8_t nwaiters;
	uint64_t reserved[2];
};
static_assert(sizeof(SignalSlot) == 128 && offsetof(SignalSlot, wq_head) == 88 &&
              offsetof(SignalSlot, watch_head) == 104);

// §3.2.
struct alignas(64) WaitSetSlot {
	obj::ObjectHeader header;
	Idx ready_head; // registrations with something to deliver, a FIFO through ready_next
	Idx ready_tail;
	Idx reg_head; // all of them, through set_next
	uint8_t reg_count;
	uint8_t reserved0[3];
	Idx waiter;
	uint32_t reserved1;
	uint64_t reserved[21];
};
static_assert(sizeof(WaitSetSlot) == 256 && offsetof(WaitSetSlot, waiter) == 80);

enum class RegState : uint8_t { Attaching, Live, Detaching };
inline constexpr uint8_t kQueued = 1 << 0, kDeadPending = 1 << 1; // rflags

// §3.3. What it joins never changes; src_next is under the source's lock, the rest the set's.
struct alignas(64) RegistrationSlot {
	obj::ObjectHeader header;
	uint32_t src_index;
	uint32_t set_index;
	uint64_t src_gen;
	uint64_t mask;
	uint64_t pending; // raised since last delivered
	uint64_t cookie;
	uint64_t timestamp_ns;
	Idx ready_next;
	Idx set_next;
	Idx src_next;
	uint8_t src_kind;
	RegState state;
	uint8_t rflags;
	uint8_t reserved0;
};
static_assert(sizeof(RegistrationSlot) == 128 && offsetof(RegistrationSlot, pending) == 88 &&
              offsetof(RegistrationSlot, src_kind) == 124);

inline SignalSlot& signal_of(obj::ObjectHeader& o)
{
	return reinterpret_cast<SignalSlot&>(o);
}
inline WaitSetSlot& set_of(obj::ObjectHeader& o)
{
	return reinterpret_cast<WaitSetSlot&>(o);
}
inline RegistrationSlot& registration_of(obj::ObjectHeader& o)
{
	return reinterpret_cast<RegistrationSlot&>(o);
}

// A kind that can be watched (LLD-02.1 §4.4).
struct SourceOps {
	uint32_t right = 0; // to watch it; 0: not a source
	Idx* (*head)(obj::ObjectHeader&) = nullptr;
	uint8_t* (*count)(obj::ObjectHeader&) = nullptr;
	uint64_t (*now)(obj::ObjectHeader&) = nullptr; // the bits its state has, under its lock
};

// The host tests' and models' controls.
struct WaitFlaws {
	bool raise_to_all = false;    // every waiter for a bit gets it
	bool copy_fail_drops = false; // events a copy could not deliver are lost
	bool ends_unheld = false;     // an unwatch frees what a dying source still lists
	bool wake_forgotten = false;  // a post to a set whose thread waits only queues
	bool initial_unseen = false;  // a new registration is not shown the source's state
	bool attach_drops = false;    // what is posted while a registration attaches is lost
	// The models' alone.
	bool bits_unlocked = false;   // a wait looks at a signal's bits before it has the lock
	bool post_unpinned = false;   // a post goes to whatever registration is in the slot now
	bool death_frees = false;     // a source's end frees its registrations, told or not
	bool expire_unlocked = false; // an expiry looks at its thread's wait before it has the lock
};
template <class W> consteval WaitFlaws wait_flaws_of()
{
	if constexpr (requires { W::wait_flaws; }) {
		return W::wait_flaws;
	} else {
		WaitFlaws f{};
#ifdef KAOS_WAIT_FLAW_RAISE_TO_ALL
		f.raise_to_all = true;
#endif
#ifdef KAOS_WAIT_FLAW_COPY_FAIL_DROPS
		f.copy_fail_drops = true;
#endif
#ifdef KAOS_WAIT_FLAW_ENDS_UNHELD
		f.ends_unheld = true;
#endif
#ifdef KAOS_WAIT_FLAW_WAKE_FORGOTTEN
		f.wake_forgotten = true;
#endif
#ifdef KAOS_WAIT_FLAW_INITIAL_UNSEEN
		f.initial_unseen = true;
#endif
#ifdef KAOS_WAIT_FLAW_ATTACH_DROPS
		f.attach_drops = true;
#endif
		return f;
	}
}

template <class P>
concept WaitPlatform =
    sched::SchedPlatform<P> && requires(uint32_t core, uint64_t va, const void* k, uint64_t n) {
	    { P::koids(core) } -> std::same_as<obj::KoidBlock&>;
	    { P::copy_out(va, k, n) } -> std::same_as<bool>;
    };

template <WaitPlatform P, class S = sched::Scheduler<P>> class Wait
{
  public:
	using W = typename P::W;
	using Order = sync::Order;
	using Status = obj::Status;
	using Kernel = std::remove_cvref_t<decltype(P::objects())>;
	using Pinned = typename Kernel::Pinned;
	using WakeHint = sched::WakeHint;

	static inline constinit SourceOps sources[object::Kinds<W>::kSlots]{};

	static void init()
	{
		using K = object::Kinds<W>;
		K::ops[uint8_t(obj::Kind::signal)] = {.teardown_small = signal_quiet,
		                                      .teardown_step = signal_ends};
		K::ops[uint8_t(obj::Kind::wait_set)] = {.teardown_small = set_empty,
		                                        .teardown_step = set_ends};
		K::ops[uint8_t(obj::Kind::registration)] = {};
		K::source_ends = source_ends;
		K::domain_reaped = domain_reaped;
		const sched::QueueOps queue{
		    .expire = expire, .unlink = unlink, .lock = [](uint64_t ref) -> uint32_t& {
			    return k().header(uint8_t(ref >> 56), uint32_t(ref)).lock;
		    }};
		S::register_queue(uint8_t(obj::Kind::signal), queue);
		S::register_queue(uint8_t(obj::Kind::wait_set), queue);
		sources[uint8_t(obj::Kind::signal)] = {
		    .right = KAOS_RIGHT_WAIT,
		    .head = [](obj::ObjectHeader& o) { return &signal_of(o).watch_head; },
		    .count = [](obj::ObjectHeader& o) { return &signal_of(o).watch_count; },
		    .now = [](obj::ObjectHeader& o) { return signal_of(o).bits; },
		};
		sources[uint8_t(obj::Kind::domain)] = {
		    .right = KAOS_RIGHT_INSPECT,
		    .head = [](obj::ObjectHeader& o) { return &object::domain_of(o).watch_head; },
		    .count = [](obj::ObjectHeader& o) { return &object::domain_of(o).watch_count; },
		    .now =
		        [](obj::ObjectHeader& o) {
			        return object::domain_of(o).life == object::Life::reaped
			                   ? uint64_t{KAOS_WS_ENDED}
							   : 0;
		        },
		};
	}

	// ---- Posts (§4.1) ------------------------------------------------------------------------

	// A source's registrations at one moment, by name.
	struct Watchers {
		uint32_t n = 0;
		Idx reg[kMaxWatchers]{};
		uint64_t gen[kMaxWatchers]{};
	};
	// Under the source's lock, together with the change the post is for.
	static void watchers(obj::ObjectHeader& src, uint8_t kind, Watchers& out)
	{
		out.n = 0;
		for (Idx i = *sources[kind].head(src); i != kNull; i = reg_at(i).src_next) {
			out.reg[out.n] = i;
			out.gen[out.n++] = gen_of(reg_at(i).header);
		}
	}
	// With no lock held.
	static void post(const Watchers& to, uint64_t bits, uint64_t timestamp_ns = 0,
	                 WakeHint hint = WakeHint::None)
	{
		for (uint32_t i = 0; i < to.n; i++) {
			post_to(to.reg[i], to.gen[i], bits, 0, timestamp_ns, hint);
		}
	}
	// Part of a source's teardown: each of its registrations is told, for the last time.
	static void source_ends(obj::ObjectHeader& src)
	{
		const uint8_t kind = k().kind_of(src);
		for (;;) {
			Idx i = kNull;
			{
				const Guard g(&src.lock, rank_of(kind));
				Idx& head = *sources[kind].head(src);
				i = head;
				if (i == kNull) {
					return;
				}
				head = reg_at(i).src_next;
				--*sources[kind].count(src);
			}
			obj::ObjectHeader& r = reg_at(i).header;
			const uint64_t gen = gen_of(r);
			post_to(i, gen, 0, KAOS_WAIT_EVENT_DEAD, 0, WakeHint::None);
			if constexpr (kFlaws.death_frees) {
				k().destroy(r, gen);
				continue;
			}
			k().release_ref(r, gen); // the source's
		}
	}

	// The last step of a domain's reap (LLD-02.3 §4.12).
	static void domain_reaped(obj::ObjectHeader& o)
	{
		Watchers to;
		{
			const Guard g(&o.lock, obj::kRankLife);
			object::set_life(object::domain_of(o), object::Life::reaped);
			watchers(o, uint8_t(obj::Kind::domain), to);
		}
		post(to, KAOS_WS_ENDED);
	}

	// ---- Signals (§4.2) ----------------------------------------------------------------------

	static Status signal_create(uint32_t core, uint32_t owner, uint64_t bits, uint32_t rights,
	                            obj::CapTable& into, uint64_t& h)
	{
		return k().create(
		    uint8_t(obj::Kind::signal), owner,
		    [&](obj::ObjectHeader& o) {
			    zero(signal_of(o));
			    signal_of(o).bits = bits;
		    },
		    rights, into, P::koids(core), h);
	}
	// The caller holds a pin.
	static uint32_t raise(SignalSlot& s, uint64_t bits)
	{
		if (bits == 0) {
			return KAOS_INVALID;
		}
		Watchers to;
		Idx woken = kNull;
		{
			const Guard g(&s.header.lock, obj::kRankObject);
			uint64_t left = bits;
			Idx* link = &s.wq_head;
			Idx last = kNull, *end = &woken;
			while (*link != kNull && left != 0) {
				ThreadSlot& t = thread_at(*link);
				const uint64_t take = left & t.wait_cookie;
				if (take == 0) {
					last = *link;
					link = &next_of(t);
					continue;
				}
				left &= kFlaws.raise_to_all ? left : ~take;
				const Idx me = *link;
				*link = next_of(t);
				next_of(t) = kNull;
				s.nwaiters--;
				*end = me;
				end = &next_of(t);
				S::wait_leave(t);
				complete(t, KAOS_OK, take);
			}
			if (*link == kNull) {
				s.wq_tail = last;
			}
			s.bits |= left;
			watchers(s.header, uint8_t(obj::Kind::signal), to);
		}
		while (woken != kNull) {
			ThreadSlot& t = thread_at(woken);
			woken = next_of(t);
			next_of(t) = kNull;
			S::wake(t);
		}
		post(to, bits);
		return KAOS_OK;
	}
	// kWaits: `t` is on the signal's queue, and the caller blocks it.
	static uint32_t signal_wait(ThreadSlot& t, const Pinned& pin, uint64_t mask, uint64_t deadline,
	                            uint64_t& taken)
	{
		if (mask == 0) {
			return KAOS_INVALID;
		}
		SignalSlot& s = signal_of(*pin.obj);
		const uint64_t early = kFlaws.bits_unlocked ? W::load(&s.bits, Order::relaxed) : 0;
		const Guard g(&s.header.lock, obj::kRankObject);
		taken = (kFlaws.bits_unlocked ? early : s.bits) & mask;
		if (taken != 0) {
			s.bits &= ~taken;
			return KAOS_OK;
		}
		if (const uint32_t no = no_wait(deadline); no != KAOS_OK) {
			return no;
		}
		if (s.nwaiters == kMaxDirectWaiters) {
			return KAOS_LIMIT;
		}
		const Idx me = index_of(t);
		(s.wq_tail != kNull ? next_of(thread_at(s.wq_tail)) : s.wq_head) = me;
		s.wq_tail = me;
		next_of(t) = kNull;
		s.nwaiters++;
		t.wait_cookie = mask;
		join(t, pin, deadline);
		return kWaits;
	}

	// ---- Wait sets (§4.4, §4.5) --------------------------------------------------------------

	static Status set_create(uint32_t core, uint32_t owner, uint32_t rights, obj::CapTable& into,
	                         uint64_t& h)
	{
		return k().create(
		    uint8_t(obj::Kind::wait_set), owner, [](obj::ObjectHeader& o) { zero(set_of(o)); },
		    rights, into, P::koids(core), h);
	}

	// A registration of `src`, or new words for the one there is. A source that is dying is told
	// of by its last event. The caller holds both pins.
	static uint32_t watch(uint32_t core, const Pinned& set, const Pinned& src, uint64_t mask,
	                      uint64_t cookie)
	{
		WaitSetSlot& s = set_of(*set.obj);
		Idx i = kNull;
		uint64_t gen = 0;
		{
			const Guard g(&s.header.lock, obj::kRankObject);
			if (RegistrationSlot* r = find(s, src); r != nullptr) {
				if (r->state != RegState::Live) {
					return KAOS_BUSY;
				}
				r->mask = mask;
				r->cookie = cookie;
				r->pending &= mask;
				i = k().index_of(r->header);
				gen = gen_of(r->header);
			} else if (s.reg_count == kMaxRegistrations) {
				return KAOS_LIMIT;
			}
		}
		if (i != kNull) {
			uint64_t now = 0;
			{
				const Guard g(&src.obj->lock, rank_of(src.kind));
				now = sources[src.kind].now(*src.obj);
			}
			post_to(i, gen, now, 0, 0, WakeHint::None);
			return KAOS_OK;
		}
		obj::ObjectHeader* o = nullptr;
		if (const Status st = k().make(
		        uint8_t(obj::Kind::registration), W::load32(&s.header.owner, Order::relaxed),
		        [&](obj::ObjectHeader& h) {
			        RegistrationSlot& r = registration_of(h);
			        zero(r);
			        r.src_index = k().index_of(*src.obj);
			        r.src_gen = src.gen;
			        r.src_kind = src.kind;
			        r.set_index = k().index_of(s.header);
			        r.mask = mask;
			        r.cookie = cookie;
			        r.state = RegState::Attaching;
		        },
		        0, P::koids(core), 2, o, gen);
		    st != Status::ok) {
			return uint32_t(st);
		}
		RegistrationSlot& r = registration_of(*o);
		i = k().index_of(*o);
		uint32_t no = KAOS_OK;
		{
			const Guard g(&s.header.lock, obj::kRankObject);
			if (find(s, src) != nullptr) {
				no = KAOS_BUSY; // another thread's, meanwhile
			} else if (s.reg_count == kMaxRegistrations) {
				no = KAOS_LIMIT;
			} else {
				r.set_next = s.reg_head;
				s.reg_head = i;
				s.reg_count++;
			}
		}
		if (no != KAOS_OK) {
			k().destroy(*o, gen);
			return no;
		}
		uint64_t now = 0;
		{
			const Guard g(&src.obj->lock, rank_of(src.kind));
			uint8_t& count = *sources[src.kind].count(*src.obj);
			if (count == kMaxWatchers) {
				no = KAOS_LIMIT;
			} else {
				Idx& head = *sources[src.kind].head(*src.obj);
				r.src_next = head;
				head = i;
				count++;
				now = kFlaws.initial_unseen ? 0 : sources[src.kind].now(*src.obj);
			}
		}
		{
			const Guard g(&s.header.lock, obj::kRankObject);
			if (no != KAOS_OK) {
				off_set(s, r);
			} else {
				r.state = RegState::Live;
			}
		}
		if (no != KAOS_OK) {
			k().destroy(*o, gen);
			return no;
		}
		post_to(i, gen, now, 0, 0, WakeHint::None);
		return KAOS_OK;
	}
	static uint32_t unwatch(const Pinned& set, const Pinned& src)
	{
		WaitSetSlot& s = set_of(*set.obj);
		RegistrationSlot* r = nullptr;
		{
			const Guard g(&s.header.lock, obj::kRankObject);
			r = find(s, src);
			if (r == nullptr) {
				return KAOS_INVALID;
			}
			if (r->state != RegState::Live) {
				return KAOS_BUSY;
			}
			off_set(s, *r);
		}
		off_source(*r);
		return KAOS_OK;
	}

	// Up to `max` events to user address `out`. kWaits: `t` waits, and will make its call again.
	static uint32_t set_wait(ThreadSlot& t, const Pinned& pin, uint64_t out, uint64_t max,
	                         uint64_t deadline, uint32_t& count)
	{
		WaitSetSlot& s = set_of(*pin.obj);
		kaos_wait_event ev[KAOS_WAITSET_MAX_EVENTS];
		Idx reg[KAOS_WAITSET_MAX_EVENTS];
		uint64_t gen[KAOS_WAITSET_MAX_EVENTS];
		uint32_t n = 0;
		{
			const Guard g(&s.header.lock, obj::kRankObject);
			if (s.waiter != kNull) {
				return KAOS_BUSY;
			}
			while (n < max && s.ready_head != kNull) {
				RegistrationSlot& r = reg_at(s.ready_head);
				reg[n] = s.ready_head;
				gen[n] = gen_of(r.header);
				s.ready_head = r.ready_next;
				if (s.ready_head == kNull) {
					s.ready_tail = kNull;
				}
				if (r.pending != 0 || (r.rflags & kDeadPending) != 0) { // its mask may be new
					ev[n++] = {r.cookie, r.pending, r.src_kind,
					           (r.rflags & kDeadPending) != 0 ? uint32_t{KAOS_WAIT_EVENT_DEAD} : 0,
					           r.timestamp_ns};
				}
				r.ready_next = kNull;
				r.rflags = 0;
				r.pending = r.timestamp_ns = 0;
			}
			if (n == 0) {
				if (const uint32_t no = no_wait(deadline); no != KAOS_OK) {
					return no;
				}
				s.waiter = index_of(t);
				join(t, pin, deadline);
				return kWaits;
			}
		}
		const bool ok = P::copy_out(out, ev, n * sizeof(ev[0]));
		for (uint32_t i = 0; i < n; i++) {
			const bool dead = (ev[i].flags & KAOS_WAIT_EVENT_DEAD) != 0;
			if (!ok) {
				if (!kFlaws.copy_fail_drops) {
					post_to(reg[i], gen[i], ev[i].bits, ev[i].flags, ev[i].timestamp_ns,
					        WakeHint::None);
				}
			} else if (dead) { // no one can unwatch it: its source has no handles
				{
					const Guard g(&s.header.lock, obj::kRankObject);
					off_set(s, reg_at(reg[i]));
				}
				k().release_ref(reg_at(reg[i]).header, gen[i]);
			}
		}
		count = n;
		return ok ? KAOS_OK : KAOS_BAD_ADDRESS;
	}

  private:
	using Threads = sched::Threads<P>;
	using Guard = obj::TicketGuard<W>;
	static constexpr WaitFlaws kFlaws = wait_flaws_of<W>();

	static Kernel& k() { return P::objects(); }
	static ThreadSlot& thread_at(Idx i) { return Threads::thread_at(i); }
	static Idx index_of(ThreadSlot& t) { return Threads::index_of(t.header); }
	static Idx& next_of(ThreadSlot& t) { return sched::wait_record(t).q_next; }
	static RegistrationSlot& reg_at(Idx i)
	{
		return registration_of(k().header(uint8_t(obj::Kind::registration), i));
	}
	static uint64_t gen_of(const obj::ObjectHeader& o) // of one the caller keeps alive
	{
		return obj::generation(W::load(&o.state, Order::relaxed));
	}
	static uint32_t rank_of(uint8_t kind)
	{
		return kind == uint8_t(obj::Kind::domain) ? obj::kRankLife : obj::kRankObject;
	}
	template <class Slot> static void zero(Slot& s)
	{
		auto* w = reinterpret_cast<uint64_t*>(reinterpret_cast<uintptr_t>(&s) + obj::kHeaderBytes);
		for (uint32_t i = 0; i < (sizeof(Slot) - obj::kHeaderBytes) / 8; i++) {
			w[i] = 0;
		}
	}

	// A pin for the length of a step. False: that incarnation is gone.
	static bool hold(obj::ObjectHeader& o, uint64_t gen)
	{
		obj::PinResult r;
		while ((r = k().try_pin(o, gen)) == obj::PinResult::limit) {
		}
		return r == obj::PinResult::pinned;
	}

	// §4.1. What comes while the registration attaches is kept in `pending`: it may be newer than
	// the state the watch has read, whose own post, once it is live, tells both.
	static void post_to(Idx i, uint64_t gen, uint64_t bits, uint32_t flags, uint64_t timestamp_ns,
	                    WakeHint hint)
	{
		RegistrationSlot& r = reg_at(i);
		if (!hold(r.header, kFlaws.post_unpinned ? gen_of(r.header) : gen)) {
			return; // unwatched since
		}
		ThreadSlot* w = nullptr;
		{
			// The set may be another by now; then the registration left this one, under this lock.
			WaitSetSlot& s = set_of(k().header(uint8_t(obj::Kind::wait_set), r.set_index));
			const Guard g(&s.header.lock, obj::kRankObject);
			const uint64_t add = bits & r.mask;
			const bool dead = (flags & KAOS_WAIT_EVENT_DEAD) != 0;
			if (r.state == RegState::Live ||
			    (r.state == RegState::Attaching && !kFlaws.attach_drops)) {
				r.pending |= add;
				if (dead) {
					r.rflags |= kDeadPending;
				}
				r.timestamp_ns =
				    timestamp_ns != 0 && (add != 0 || dead) ? timestamp_ns : r.timestamp_ns;
			}
			if (r.state == RegState::Live && (r.pending != 0 || (r.rflags & kDeadPending) != 0)) {
				if ((r.rflags & kQueued) == 0) {
					r.rflags |= kQueued;
					r.ready_next = kNull;
					(s.ready_tail != kNull ? reg_at(s.ready_tail).ready_next : s.ready_head) = i;
					s.ready_tail = i;
				}
				if (!kFlaws.wake_forgotten) {
					w = take_waiter(s);
				}
				if (w != nullptr) {
					crucible::frame_rewind_call(Threads::saved(*w).frame);
				}
			}
		}
		k().unpin(r.header);
		if (w != nullptr) {
			S::wake(*w, hint);
		}
	}

	// Under the set's lock.
	static ThreadSlot* take_waiter(WaitSetSlot& s)
	{
		if (s.waiter == kNull) {
			return nullptr;
		}
		ThreadSlot& t = thread_at(s.waiter);
		s.waiter = kNull;
		S::wait_leave(t);
		return &t;
	}
	static RegistrationSlot* find(WaitSetSlot& s, const Pinned& src)
	{
		const uint32_t index = k().index_of(*src.obj);
		for (Idx i = s.reg_head; i != kNull; i = reg_at(i).set_next) {
			RegistrationSlot& r = reg_at(i);
			if (r.src_kind == src.kind && r.src_index == index && r.src_gen == src.gen) {
				return &r;
			}
		}
		return nullptr;
	}
	static void off_set(WaitSetSlot& s, RegistrationSlot& r)
	{
		const Idx me = k().index_of(r.header);
		r.state = RegState::Detaching;
		Idx* link = &s.reg_head;
		while (*link != me) {
			link = &reg_at(*link).set_next;
		}
		*link = r.set_next;
		s.reg_count--;
		if ((r.rflags & kQueued) != 0) {
			Idx prev = kNull;
			for (Idx i = s.ready_head; i != me; i = reg_at(i).ready_next) {
				prev = i;
			}
			(prev != kNull ? reg_at(prev).ready_next : s.ready_head) = r.ready_next;
			if (s.ready_tail == me) {
				s.ready_tail = prev;
			}
			r.rflags = 0;
		}
	}
	// One that has left its set: off its source, unless the source is dying and will do that.
	static void off_source(RegistrationSlot& r)
	{
		const uint64_t gen = gen_of(r.header);
		obj::ObjectHeader& src = k().header(r.src_kind, r.src_index);
		if (hold(src, r.src_gen)) {
			{
				const Guard g(&src.lock, rank_of(r.src_kind));
				const Idx me = k().index_of(r.header);
				Idx* link = sources[r.src_kind].head(src);
				while (*link != me) {
					link = &reg_at(*link).src_next;
				}
				*link = r.src_next;
				--*sources[r.src_kind].count(src);
			}
			k().unpin(src);
			k().release_ref(r.header, gen);
		} else if (kFlaws.ends_unheld) {
			k().destroy(r.header, gen);
			return;
		}
		k().release_ref(r.header, gen); // the set's
	}

	// ---- Waits -------------------------------------------------------------------------------

	// The answer of a thread the caller owns.
	static void complete(ThreadSlot& t, uint64_t status, uint64_t r1 = 0)
	{
		crucible::Frame& f = Threads::saved(t).frame;
		answer(f, status, r1);
		if constexpr (requires { P::answered(uint64_t{}, uint64_t{}, f); }) {
			P::answered(crucible::frame_call_number(f), 0, f);
		}
	}
	// Why a wait until `deadline` is none; else OK.
	static uint32_t no_wait(uint64_t deadline)
	{
		if (deadline == 1) {
			return KAOS_WOULD_BLOCK;
		}
		return deadline > 1 && deadline <= P::now_ns() ? KAOS_TIMED_OUT : KAOS_OK;
	}
	static void join(ThreadSlot& t, const Pinned& on, uint64_t deadline)
	{
		S::wait_join(t, sched::queue_ref(on.kind, k().index_of(*on.obj)), on.gen,
		             sched::WaitKind::Restartable, deadline == 0 ? time::kNever : deadline);
	}

	// Takes `t` off the queue it is on, if it is there still and that is wait `serial`, if one is
	// given. A dead object's slot is not reused before its queue is empty.
	static bool leave(ThreadSlot& t, const uint64_t* serial)
	{
		const uint64_t ref = W::load(&sched::wait_record(t).blocked_ref, Order::acquire);
		if (ref == 0) {
			return false;
		}
		obj::ObjectHeader& o = k().header(uint8_t(ref >> 56), uint32_t(ref));
		const auto there = [&] {
			return W::load(&sched::wait_record(t).blocked_ref, Order::relaxed) == ref &&
			       (serial == nullptr || sched::wait_record(t).wait_serial == *serial);
		};
		const bool early = kFlaws.expire_unlocked && there();
		const Guard g(&o.lock, obj::kRankObject);
		if (!early && !there()) {
			return false; // whoever took it off wakes it
		}
		if (ref >> 56 == uint8_t(obj::Kind::wait_set)) {
			(void)take_waiter(set_of(o));
			return true;
		}
		SignalSlot& s = signal_of(o);
		const Idx me = index_of(t);
		Idx prev = kNull;
		for (Idx i = s.wq_head; i != me; i = next_of(thread_at(i))) {
			KAOS_WORLD_ASSERT(W, i != kNull); // it is there: blocked_ref says so
			prev = i;
		}
		(prev != kNull ? next_of(thread_at(prev)) : s.wq_head) = next_of(t);
		if (s.wq_tail == me) {
			s.wq_tail = prev;
		}
		next_of(t) = kNull;
		s.nwaiters--;
		S::wait_leave(t);
		return true;
	}
	// Every wait here can be made again.
	static bool unlink(ThreadSlot& t, sched::Ends /*ends*/) { return leave(t, nullptr); }
	static void expire(ThreadSlot& t, uint64_t serial)
	{
		if (leave(t, &serial)) {
			complete(t, KAOS_TIMED_OUT);
			S::wake(t);
		}
	}

	// ---- The ends (§4.8) ---------------------------------------------------------------------

	static bool signal_quiet(obj::ObjectHeader& o)
	{
		const Guard g(&o.lock, obj::kRankObject);
		return signal_of(o).wq_head == kNull && signal_of(o).watch_head == kNull;
	}
	static bool signal_ends(obj::ObjectHeader& o)
	{
		SignalSlot& s = signal_of(o);
		for (uint32_t i = 0; i < kDrainUnits; i++) {
			ThreadSlot* t = nullptr;
			{
				const Guard g(&o.lock, obj::kRankObject);
				if (s.wq_head != kNull) {
					t = &thread_at(s.wq_head);
					s.wq_head = next_of(*t);
					next_of(*t) = kNull;
					S::wait_leave(*t);
				}
			}
			if (t == nullptr) {
				source_ends(o);
				return true;
			}
			complete(*t, KAOS_REVOKED);
			S::wake(*t);
		}
		return false;
	}
	static bool set_empty(obj::ObjectHeader& o)
	{
		const Guard g(&o.lock, obj::kRankObject);
		return set_of(o).reg_head == kNull && set_of(o).waiter == kNull;
	}
	static bool set_ends(obj::ObjectHeader& o)
	{
		WaitSetSlot& s = set_of(o);
		ThreadSlot* t = nullptr;
		{
			const Guard g(&o.lock, obj::kRankObject);
			t = take_waiter(s);
		}
		if (t != nullptr) {
			complete(*t, KAOS_REVOKED);
			S::wake(*t);
		}
		for (;;) { // kMaxRegistrations at most
			RegistrationSlot* r = nullptr;
			{
				const Guard g(&o.lock, obj::kRankObject);
				if (s.reg_head == kNull) {
					return true;
				}
				r = &reg_at(s.reg_head);
				off_set(s, *r);
			}
			off_source(*r);
		}
	}
};

} // namespace kaos::core::wait
