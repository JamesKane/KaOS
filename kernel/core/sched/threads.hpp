// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Domains and threads as objects (LLD-02.3 §3.6, §4.5.1, §4.10, §4.13; LLD-02.5 §4.10): their
// kinds' hooks, creation, and a thread's end. Which thread runs is the scheduler's.
//
// REFERENCES. A thread holds itself until it exits, its context until it exits, and its domain
// until its slot is freed (the owner's reference). So a thread runs on when every handle to it is
// closed, and its context frame outlives its exit for whoever still pins it.
//
// A thread is on its domain's list, and counted, from creation to exit. Both change under the
// domain's life lock (rank 20), where a dying domain is refused new threads: after the lock that
// made it dying is dropped, the list only shrinks.
//
// FRAMES. The context frame and the vector area are taken at creation (LLD-01.2 §3.4), so no
// switch can fail for want of one, and are freed by the slot's teardown.
#pragma once

#include "../object/domain.hpp"
#include "../object/kinds.hpp"
#include "context.hpp"
#include "slots.hpp"
#include "wait.hpp"

#include <concepts>
#include <crucible/context.hpp>
#include <kaos/object/kernel.hpp>
#include <kaos/object/lock.hpp>

namespace kaos::core::sched {

using object::DomainSlot;
using object::Life;
namespace obj = kaos::object;

struct ThreadEntry {
	uint64_t pc = 0, sp = 0, tp = 0, arg0 = 0, arg1 = 0;
	uint64_t exit_word = 0;
	const char* name = nullptr; // kThreadNameMax bytes, or null
	uint32_t msg_pfn = 0;       // its message page, with one unit of its own; 0: none
};

// The Crucible and the frame allocator, to this file. Everything is static: the kinds' hooks
// carry no state.
template <class P>
concept ThreadPlatform =
    obj::ObjectWorld<typename P::W> &&
    requires(uint64_t pfn, crucible::sv::Space& s, uint32_t domain) {
	    { P::objects() } -> std::same_as<obj::Kernel<typename P::W, object::Kinds<typename P::W>>&>;
	    { P::context_alloc() } -> std::same_as<uint64_t>; // a zeroed frame; 0: none
	    { P::context_free(pfn) } -> std::same_as<void>;
	    { P::context_at(pfn) } -> std::same_as<crucible::ThreadContext*>;
	    { P::context_pfn(uint64_t{}) } -> std::same_as<uint64_t>; // of a context's address
	    { P::vlenb() } -> std::same_as<uint64_t>;                 // 0: no V
	    { P::vec_alloc() } -> std::same_as<uint64_t>;             // 32 * vlenb contiguous; 0: none
	    { P::vec_free(pfn) } -> std::same_as<void>;
	    { P::vec_frames() } -> std::same_as<uint64_t>; // what vec_alloc gives
	    { P::space_create(s, domain) } -> std::same_as<bool>;
	    { P::space_destroy(s) } -> std::same_as<void>;
	    { P::charge_frames(domain, int64_t{}) } -> std::same_as<void>; // frames_used; 0: nobody's
	    // One step of the end of a domain's mappings (LLD-02.4 §4.15); true: none is left.
	    { P::unmap_all(std::declval<DomainSlot&>()) } -> std::same_as<bool>;
	    { P::step_abandon(std::declval<ThreadSlot&>()) } -> std::same_as<void>;
	    // A dying domain's last thread went; the caller keeps the domain. Its reap goes on.
	    { P::domain_empty(std::declval<DomainSlot&>()) } -> std::same_as<void>;
    };

// The host tests' controls.
#ifdef KAOS_THREADS_FLAW_NO_SELF_REF
inline constexpr bool kFlawNoSelfRef = true;
#else
inline constexpr bool kFlawNoSelfRef = false;
#endif
#ifdef KAOS_THREADS_FLAW_CHILD_OF_DYING
inline constexpr bool kFlawChildOfDying = true;
#else
inline constexpr bool kFlawChildOfDying = false;
#endif
#ifdef KAOS_THREADS_FLAW_JOIN_DYING
inline constexpr bool kFlawJoinDying = true;
#else
inline constexpr bool kFlawJoinDying = false;
#endif

struct ThreadFlaws {
	bool life_unlocked = false; // O-11: a parent's life is looked at before its lock is taken
	bool linked_unborn = false; // O-11: a child is on its parent's list before it can be pinned
	bool stop_early = false;    // a new thread's domain is asked for its stops before the link
};
template <class W> consteval ThreadFlaws thread_flaws_of()
{
	if constexpr (requires { W::thread_flaws; }) {
		return W::thread_flaws;
	} else {
		return {};
	}
}

template <ThreadPlatform P> class Threads
{
  public:
	using W = typename P::W;
	using K = object::Kinds<W>;
	using Kernel = obj::Kernel<W, K>;
	using Order = sync::Order;
	using Status = obj::Status;
	using LifeLock = obj::TicketGuard<W>;

	// The kinds' hooks, before the first domain. The object self-test (stress.hpp) uses the
	// kinds without them, so it runs first.
	static void init()
	{
		K::ops[uint8_t(obj::Kind::domain)] = {.teardown_small = never_small,
		                                      .teardown_step = domain_teardown};
		K::ops[uint8_t(obj::Kind::thread)] = {.teardown_step = thread_teardown};
		K::domain = {.table = table, .live = live, .charge = charge, .uncharge = uncharge};
	}

	static uint32_t index_of(ObjectHeader& o) { return P::objects().index_of(o); }
	static DomainSlot& domain_at(uint32_t i)
	{
		return object::domain_of(P::objects().header(uint8_t(obj::Kind::domain), i));
	}
	static ThreadSlot& thread_at(Idx i)
	{
		return thread_of(P::objects().header(uint8_t(obj::Kind::thread), i));
	}
	static SchedContextSlot& context_at(Idx i)
	{
		return context_of(P::objects().header(uint8_t(obj::Kind::sched_context), i));
	}
	static uint64_t koid_of(const ThreadSlot& t) { return W::load(&t.header.koid, Order::relaxed); }
	static crucible::ThreadContext& saved(ThreadSlot& t)
	{
		return *reinterpret_cast<crucible::ThreadContext*>(t.ctx_va);
	}

	// ---- Domains -----------------------------------------------------------------------------

	// A live domain with an empty table and an address space, with one handle in `into`. Its owner
	// is its parent in the domain tree, unless that is 0. `revoked`: the parent is dying (§4.12).
	static Status domain_create(uint32_t owner, uint32_t authorities, uint32_t rights,
	                            obj::CapTable& into, obj::KoidBlock& kb, uint64_t& h,
	                            uint64_t* koid = nullptr)
	{
		Kernel& k = P::objects();
		obj::CapTable table;
		if (Status s = obj::table_init<W>(table); s != Status::ok) {
			return s;
		}
		crucible::sv::Space space{};
		if (!P::space_create(space, 0)) {
			obj::table_release<W>(table);
			return Status::no_memory;
		}
		constexpr bool kUnborn = thread_flaws_of<W>().linked_unborn;
		bool made = false, refused = false;
		const auto link = [&](DomainSlot& d) {
			refused = owner != 0 && !link_child(domain_at(owner), d);
		};
		const Status s = k.create_entered(
		    uint8_t(obj::Kind::domain), owner,
		    [&](ObjectHeader& o) {
			    DomainSlot& d = object::domain_of(o);
			    zero_body(d);
			    d.table = table;
			    d.table.domain = index_of(o);
			    d.space = space;
			    d.space.domain = index_of(o);
			    // Taken for nobody: its page tables, and its table's directory.
			    W::store(&d.frames_used, uint64_t{space.tables} + 1, Order::relaxed);
			    d.life = Life::live;
			    d.authorities = authorities;
			    made = true;
			    if (kUnborn) {
				    link(d);
			    }
		    },
		    [&](ObjectHeader& o) {
			    if (!kUnborn) {
				    link(object::domain_of(o));
			    }
			    return refused ? Status::revoked : Status::ok;
		    },
		    rights, into, kb, h, 1, koid);
		if (!made) { // else its teardown gives them back
			P::space_destroy(space);
			obj::table_release<W>(table);
		}
		return s;
	}

	// ---- Threads -----------------------------------------------------------------------------

	// A `Created` thread of `d` on context `sc`, with one handle in `into`. The caller pins both.
	// `revoked`: the domain is dying.
	static Status thread_create(DomainSlot& d, SchedContextSlot& sc, const ThreadEntry& e,
	                            uint32_t rights, obj::CapTable& into, uint64_t& h,
	                            uint64_t* koid = nullptr)
	{
		Kernel& k = P::objects();
		if (Status s = k.add_ref(sc.header); s != Status::ok) {
			drop_message_page(e.msg_pfn);
			return s;
		}
		const uint64_t vlenb = P::vlenb();
		const uint64_t frame = P::context_alloc();
		const uint64_t vec =
		    frame != 0 && vlenb > crucible::kVecInlineMaxVlenb ? P::vec_alloc() : 0;
		if (frame == 0 || (vlenb > crucible::kVecInlineMaxVlenb && vec == 0)) {
			if (frame != 0) {
				P::context_free(frame);
			}
			drop_message_page(e.msg_pfn);
			drop_context(sc);
			return Status::no_memory;
		}
		const uint32_t domain = index_of(d.header);
		P::charge_frames(domain, context_frames(vec));
		crucible::ThreadContext& ctx = *P::context_at(frame);
		crucible::ctx_init(ctx, vlenb != 0);
		ctx.vec_ext = vec;
		ipc_of(reinterpret_cast<uint64_t>(&ctx)).msg_pfn = e.msg_pfn;
		crucible::frame_init_entry(ctx.frame, e.pc, e.sp, e.arg0, e.arg1, 0, e.tp);
		W::fetch_add32(&sc.bound_threads, 1, Order::relaxed);

		bool made = false;
		obj::KoidBlock newest{}; // join_domain wants the koids to grow, whatever core makes them
		const Status s = k.create_entered(
		    uint8_t(obj::Kind::thread), index_of(d.header),
		    [&](ObjectHeader& o) {
			    ThreadSlot& t = thread_of(o);
			    slot_init(t, index_of(d.header), index_of(sc.header));
			    t.ctx_va = reinterpret_cast<uint64_t>(&ctx);
			    t.exit_word = e.exit_word;
			    for (uint32_t i = 0; e.name != nullptr && i < kThreadNameMax; i++) {
				    t.name[i] = e.name[i];
			    }
			    made = true;
		    },
		    [&](ObjectHeader& o) {
			    if (join_domain(d, thread_of(o))) {
				    return Status::ok;
			    }
			    unbind(sc); // born Exited: its teardown gives back the rest
			    return Status::revoked;
		    },
		    rights, into, newest, h,
		    kFlawNoSelfRef ? 1 : 2, // the handle's, and its own until it exits
		    koid);
		if (!made) {
			unbind(sc);
			free_frames(domain, ctx);
		}
		return s;
	}

	// A kernel thread (LLD-02.5 §4.8), Blocked and pinned to `core`: no frame, no domain, and it
	// never ends. Its own reference keeps it when the caller drops the handle.
	static Status kernel_thread_create(SchedContextSlot& sc, uint32_t core, obj::CapTable& into,
	                                   obj::KoidBlock& kb, uint64_t& h, Idx& made)
	{
		Kernel& k = P::objects();
		if (Status s = k.add_ref(sc.header); s != Status::ok) {
			return s;
		}
		W::fetch_add32(&sc.bound_threads, 1, Order::relaxed);
		const Status s = k.create(
		    uint8_t(obj::Kind::thread), 0,
		    [&](ObjectHeader& o) {
			    ThreadSlot& t = thread_of(o);
			    slot_init(t, 0, index_of(sc.header));
			    t.tflags = kKernelThread | kPinned;
			    t.core = uint16_t(core);
			    t.state = State::Blocked;
			    made = index_of(o);
		    },
		    0, into, kb, h, 2);
		if (made == kNull) {
			unbind(sc);
		}
		return s;
	}

	// The end of a thread (§4.10), once, on the core that ran it or for one that never will:
	// it leaves its domain, its context and itself. The caller took it off every queue. The slot
	// may be freed before this returns unless the caller pins it.
	static void thread_exited(ThreadSlot& t)
	{
		if (t.step_kind != StepKind::None) { // killed between a call's steps
			P::step_abandon(t);
		}
		if constexpr (requires { P::ipc_end(t); }) {
			P::ipc_end(t);
		}
		const uint64_t gen = obj::generation(W::load(&t.header.state, Order::relaxed));
		leave(t, true);
		P::objects().release_ref(t.header, gen);
	}

	static State state(const ThreadSlot& t)
	{
		return State(__atomic_load_n(reinterpret_cast<const uint8_t*>(&t.state), __ATOMIC_ACQUIRE));
	}
	static void set_state(ThreadSlot& t, State s)
	{
		__atomic_store_n(reinterpret_cast<uint8_t*>(&t.state), uint8_t(s), __ATOMIC_RELEASE);
	}

	// A thread's hold on its context ends.
	static void unbind(SchedContextSlot& sc)
	{
		W::fetch_add32(&sc.bound_threads, ~uint32_t{0}, Order::relaxed);
		drop_context(sc);
	}

	// ---- The end of a domain (reap.hpp) ------------------------------------------------------

	// Under the life lock, of a live one: from here on nothing joins it, and the reap has a
	// reference of its own.
	static Status begin_end(DomainSlot& d, int64_t code)
	{
		if (const Status s = P::objects().add_ref(d.header); s != Status::ok) {
			return s;
		}
		d.exit_code = code;
		d.reap_thread = d.threads;
		d.reap_child = d.first_child;
		object::set_life(d, Life::dying);
		return Status::ok;
	}
	// One step of its handles, K slots. True: all of them, and no other can be put in.
	static bool close_handles(DomainSlot& d)
	{
		if (d.reap_slot == 0) {
			obj::table_shut<W>(d.table);
		}
		const uint32_t end = uint32_t{d.table.leaves} * obj::kLeafSlots;
		for (uint32_t n = 0; d.reap_slot < end && n < obj::kStepUnits; n++, d.reap_slot++) {
			const obj::TableSlot* p = obj::detail::slot_ptr<W>(d.table, d.reap_slot);
			const uint64_t w0 = W::load(&p->w0, Order::relaxed);
			if (obj::w0_state(w0) == obj::SlotState::live) {
				(void)P::objects().cap_close(d.table,
				                             obj::make_handle(obj::w0_gen(w0), d.reap_slot), false);
			}
		}
		return d.reap_slot >= end;
	}
	// Its table's frames and its page tables, and where its faults went. Nothing is mapped, and
	// nobody runs in it.
	static void give_back(DomainSlot& d)
	{
		faults_to(d, 0, 0, 0);
		obj::table_release<W>(d.table);
		const LifeLock g(&d.space_lock, obj::kRankSpace);
		if (d.space.root_pa != 0) {
			P::space_destroy(d.space);
			d.space.root_pa = 0; // who has a handle still finds it gone (LLD-02.4 §4.15)
		}
	}
	// What the faults of its threads go to from now on, whose reference (and side count, for a
	// kind that has one) is the domain's; gen 0: nothing. What they went to is let go.
	static void faults_to(DomainSlot& d, uint8_t kind, uint32_t index, uint64_t gen)
	{
		uint8_t old_kind;
		uint32_t old_index;
		uint64_t old_gen;
		{
			const LifeLock g(&d.header.lock, obj::kRankLife);
			old_kind = std::exchange(d.fault_kind, kind);
			old_index = std::exchange(d.fault_index, index);
			old_gen = std::exchange(d.fault_gen, gen);
		}
		if (old_gen != 0) {
			P::objects().release_named(P::objects().header(old_kind, old_index), old_gen,
			                           (K::counted_right(old_kind) & KAOS_RIGHT_CALL) != 0);
		}
	}
	static void unlink_child(DomainSlot& d)
	{
		if (d.parent == 0) {
			return;
		}
		DomainSlot& parent = domain_at(d.parent);
		const uint32_t me = index_of(d.header);
		bool last;
		{
			const LifeLock g(&parent.header.lock, obj::kRankLife);
			if (d.prev_sibling != 0) {
				domain_at(d.prev_sibling).next_sibling = d.next_sibling;
			} else {
				parent.first_child = d.next_sibling;
			}
			if (d.next_sibling != 0) {
				domain_at(d.next_sibling).prev_sibling = d.prev_sibling;
			}
			if (parent.reap_child == me) {
				parent.reap_child = d.next_sibling;
			}
			d.parent = d.next_sibling = d.prev_sibling = 0;
			last = parent.first_child == 0 && parent.life == Life::dying;
		}
		if (last) {
			P::domain_empty(parent);
		}
		drop_parent(parent);
	}

  private:
	template <class Slot> static void zero_body(Slot& s)
	{
		auto* w = reinterpret_cast<uint64_t*>(reinterpret_cast<uintptr_t>(&s) + obj::kHeaderBytes);
		for (uint32_t i = 0; i < (sizeof(Slot) - sizeof(ObjectHeader)) / 8; i++) {
			W::store(&w[i], 0, Order::relaxed); // an address wake may look at a slot that is free
		}
	}

	// The domain tree (LLD-02.3 §4.12), each list under the parent's life lock. The link holds a
	// reference to the parent. False: the parent is dying.
	static bool link_child(DomainSlot& parent, DomainSlot& d)
	{
		if (P::objects().add_ref(parent.header) != Status::ok) {
			return false;
		}
		const uint32_t me = index_of(d.header);
		const bool early = thread_flaws_of<W>().life_unlocked && live(parent.header);
		{
			const LifeLock g(&parent.header.lock, obj::kRankLife);
			if (kFlawChildOfDying || early || parent.life == Life::live) {
				d.parent = index_of(parent.header);
				d.next_sibling = parent.first_child;
				if (parent.first_child != 0) {
					domain_at(parent.first_child).prev_sibling = me;
				}
				parent.first_child = me;
				return true;
			}
		}
		drop_parent(parent);
		return false;
	}
	static void drop_parent(DomainSlot& parent)
	{
		P::objects().release_ref(parent.header,
		                         obj::generation(W::load(&parent.header.state, Order::relaxed)));
	}

	static void slot_init(ThreadSlot& t, uint32_t domain, Idx sched)
	{
		zero_body(t);
		t.domain = domain;
		t.sched = sched;
		t.state = State::Created;
		t.rq_next = t.rq_prev = t.queue_next = t.queue_prev = t.throttle_next = kNull;
		t.rq_link = t.timer_link = {kNull, kNull, 0};
	}

	// §4.12's rule: false, and the thread is Exited, if the domain is dying.
	static bool join_domain(DomainSlot& d, ThreadSlot& t)
	{
		constexpr bool kEarly = thread_flaws_of<W>().stop_early;
		const bool early = kEarly && stopped(d);
		const LifeLock g(&d.header.lock, obj::kRankLife);
		if (!kFlawJoinDying && d.life != Life::live) {
			t.state = State::Exited;
			return false;
		}
		// By koid, for whoever walks the list a part at a time: this one's is the newest, but for
		// those that other cores have begun to make since.
		const uint32_t me = index_of(t.header);
		uint32_t after = d.threads_tail;
		while (after != 0 && koid_of(thread_at(after)) > koid_of(t)) {
			after = thread_at(after).domain_prev;
		}
		t.domain_prev = after;
		t.domain_next = after != 0 ? thread_at(after).domain_next : d.threads;
		(after != 0 ? thread_at(after).domain_next : d.threads) = me;
		(t.domain_next != 0 ? thread_at(t.domain_next).domain_prev : d.threads_tail) = me;
		d.live_threads++;
		// Born stopped (LLD-02.7 §4.11): a walk that began before this does not come by here.
		if (kEarly ? early : stopped(d)) {
			W::store32(&t.orders, kStopPending, Order::relaxed);
		}
		return true;
	}
	static bool stopped(const DomainSlot& d)
	{
		return W::load32(&d.stop_count, Order::relaxed) != 0;
	}
	// `ran`: it ended, and was not merely never made. A live domain ends with its last thread.
	static void leave(ThreadSlot& t, bool ran)
	{
		if (t.domain != 0) {
			DomainSlot& d = domain_at(t.domain);
			bool last;
			{
				const LifeLock g(&d.header.lock, obj::kRankLife);
				if (t.domain_prev != 0) {
					thread_at(t.domain_prev).domain_next = t.domain_next;
				} else {
					d.threads = t.domain_next;
				}
				(t.domain_next != 0 ? thread_at(t.domain_next).domain_prev : d.threads_tail) =
				    t.domain_prev;
				if (d.reap_thread == index_of(t.header)) {
					d.reap_thread = t.domain_next;
				}
				t.domain_next = t.domain_prev = 0;
				last = --d.live_threads == 0;
				if (last && ran && d.life == Life::live) {
					(void)begin_end(d, t.exit_code); // t keeps d: it has a reference to add to
				}
				last = last && d.life == Life::dying;
			}
			set_state(t, State::Exited);
			if (last) {
				P::domain_empty(d); // the thread's owner reference keeps d
			}
		} else {
			set_state(t, State::Exited);
		}
		unbind(context_at(t.sched));
	}
	static void drop_context(SchedContextSlot& sc)
	{
		P::objects().release_ref(sc.header,
		                         obj::generation(W::load(&sc.header.state, Order::relaxed)));
	}
	// The thread's unit of the frame; the memory it is a page of may be gone.
	static void drop_message_page(uint32_t pfn)
	{
		if constexpr (requires { P::message_page_drop(pfn); }) {
			if (pfn != 0) {
				P::message_page_drop(pfn);
			}
		}
	}
	static int64_t context_frames(uint64_t vec)
	{
		return 1 + (vec != 0 ? int64_t(P::vec_frames()) : 0);
	}
	static void free_frames(uint32_t domain, crucible::ThreadContext& ctx)
	{
		drop_message_page(uint32_t(ipc_of(reinterpret_cast<uint64_t>(&ctx)).msg_pfn));
		P::charge_frames(domain, -context_frames(ctx.vec_ext));
		if (ctx.vec_ext != 0) {
			P::vec_free(ctx.vec_ext);
		}
		P::context_free(P::context_pfn(reinterpret_cast<uint64_t>(&ctx)));
	}

	// ---- Hooks -------------------------------------------------------------------------------

	static bool never_small(ObjectHeader&) { return false; }

	static bool thread_teardown(ObjectHeader& o)
	{
		ThreadSlot& t = thread_of(o);
		if (state(t) != State::Exited) { // its handle could not be installed: it never ran
			leave(t, false);
		}
		free_frames(t.domain, saved(t));
		return true;
	}

	// The record's end. One that never was killed and had no thread has no reap: this is it.
	static bool domain_teardown(ObjectHeader& o)
	{
		DomainSlot& d = object::domain_of(o);
		if (!close_handles(d) || !P::unmap_all(d)) {
			return false;
		}
		if (K::source_ends != nullptr) {
			K::source_ends(o);
		}
		give_back(d);
		KAOS_WORLD_ASSERT(W, W::load(&d.frames_used, Order::relaxed) == 0);
		KAOS_WORLD_ASSERT(W, W::load32(&d.charged, Order::relaxed) == 0); // each held a reference
		unlink_child(d);
		return true;
	}

	static obj::CapTable* table(ObjectHeader& o) { return &object::domain_of(o).table; }
	static bool live(ObjectHeader& o)
	{
		const LifeLock g(&o.lock, obj::kRankLife);
		return object::domain_of(o).life == Life::live;
	}
	// §4.13 in P1: the counters without limits.
	static Status charge(ObjectHeader& o, uint32_t n)
	{
		W::fetch_add32(&object::domain_of(o).objects_used, n, Order::relaxed);
		W::fetch_add32(&object::domain_of(o).charged, n, Order::relaxed);
		return Status::ok;
	}
	static void uncharge(ObjectHeader& o, uint32_t n)
	{
		W::fetch_add32(&object::domain_of(o).objects_used, uint32_t{0} - n, Order::relaxed);
		W::fetch_add32(&object::domain_of(o).charged, uint32_t{0} - n, Order::relaxed);
	}
};

} // namespace kaos::core::sched
