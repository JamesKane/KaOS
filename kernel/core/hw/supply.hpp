// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Supplies (LLD-02.6 §4.9) on the kernel's objects: the logic is lib/hwlife's, the leases are
// lease.hpp's, and an end is the work queue's to run.
//
// A supply and a lease that is bound to it know of each other by a LINK, an object that is on both
// their lists. Neither holds the other: whichever goes first takes the link off the other's list,
// under G. A supply's parents it holds by a reference each, so that a handle that is closed does
// not end what others depend on; a parent that is destroyed takes itself off its dependents.
//
// The slot of a supply that dies as it ends is given back when its end is over: its teardown is
// parked in the queue (work.hpp).
#pragma once

#include "lease.hpp"

#include <array>

namespace kaos::core::hw {

template <class P, class S> class Supply
{
	using HwT = Hw<P, S>;

  public:
	using W = typename P::W;
	using Order = sync::Order;
	using Status = obj::Status;
	using Kernel = std::remove_cvref_t<decltype(P::objects())>;
	using Pinned = typename Kernel::Pinned;
	using Wait = wait::Wait<P, S>;
	using State = hwlife::SupplyState;

	static constexpr uint8_t kSupply = uint8_t(obj::Kind::supply),
	                         kLink = uint8_t(obj::Kind::supply_link);
	static constexpr uint32_t kSupplyRights =
	    uint32_t{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_BIND | KAOS_RIGHT_END;

	static void init()
	{
		using K = object::Kinds<W>;
		K::ops[kSupply] = {
		    .on_kill = [](obj::ObjectHeader& o) { Logic::abandon(k().index_of(o), P::now_ns()); },
		    .teardown_small = [](obj::ObjectHeader&) { return false; },
		    .teardown_step = ends,
		    .teardown_waits = Work::park,
		};
		K::ops[kLink] = {.teardown_small = [](obj::ObjectHeader&) { return true; },
		                 .teardown_step = [](obj::ObjectHeader&) { return true; }};
		Wait::sources[kSupply] = {
		    .right = KAOS_RIGHT_INSPECT,
		    .head = [](obj::ObjectHeader& o) { return &supply_of(o).watch_head; },
		    .count = [](obj::ObjectHeader& o) { return &supply_of(o).watch_count; },
		    .now = [](obj::ObjectHeader& o) { return uint64_t{supply_of(o).told}; },
		};
		S::register_timer(sched::TimerClass::Supply,
		                  {.kind = kSupply,
		                   .node = [](obj::ObjectHeader& o) { return &supply_of(o).timer; },
		                   .expire = Work::push});
	}

	static uint32_t create(uint32_t core, uint32_t owner, const Pinned* parents, uint32_t n,
	                       obj::CapTable& into, uint64_t& h)
	{
		Pinned made;
		if (const Status s = make<SupplySlot>(core, owner, kSupply, KAOS_RIGHT_MANAGE, made);
		    s != Status::ok) {
			return uint32_t(s);
		}
		SupplySlot& x = supply_of(*made.obj);
		std::array<Idx, KAOS_SUPPLY_MAX_PARENTS> of{}, links{};
		uint32_t have = 0; // the parents whose link and reference it has
		Status s = Status::ok;
		for (; have < n && s == Status::ok; have += s == Status::ok) {
			s = k().add_ref(*parents[have].obj);
			if (s == Status::ok) {
				s = link(core, owner, k().index_of(*parents[have].obj), links[have]);
				if (s != Status::ok) {
					k().release_ref(*parents[have].obj, parents[have].gen);
				}
			}
			of[have] = k().index_of(*parents[have].obj);
		}
		if (s == Status::ok) {
			s = room(of.data(), n);
		}
		if (s == Status::ok) {
			s = Logic::create(k().index_of(*made.obj), koid_of(*made.obj),
			                  std::span<const Idx>(of.data(), n),
			                  std::span<const Idx>(links.data(), n));
			const GraphGuard g;
			for (uint32_t i = 0; i < n; i++) {
				if (s != Status::ok) {
					slot(of[i]).ndep--;
				} else {
					x.parent[i] = of[i];
					x.parent_gen[i] = parents[i].gen;
				}
			}
		}
		if (s != Status::ok) {
			for (uint32_t i = 0; i < have; i++) {
				drop(links[i]);
				k().release_ref(*parents[i].obj, parents[i].gen);
			}
			k().release_ref(*made.obj, made.gen);
			return uint32_t(s);
		}
		return uint32_t(HwT::give(made, kSupplyRights, into, h));
	}

	static uint32_t bind(uint32_t core, uint32_t owner, const Pinned& supply, const Pinned& lease)
	{
		if (HwT::is_root(lease_of(*lease.obj))) {
			return KAOS_INVALID;
		}
		Idx l = 0;
		if (const Status s = link(core, owner, k().index_of(*supply.obj), l); s != Status::ok) {
			return uint32_t(s);
		}
		bool linked = false;
		const Status s =
		    Logic::bind(k().index_of(*supply.obj), k().index_of(*lease.obj), l, linked);
		if (!linked) {
			drop(l);
		}
		return uint32_t(s);
	}

	static uint32_t end(const Pinned& supply, uint64_t ns, uint64_t& was)
	{
		if (ns > kSupplyEndMaxNs) {
			return KAOS_INVALID;
		}
		const State s = Logic::end(k().index_of(*supply.obj),
		                           P::now_ns() + (ns != 0 ? ns : P::lease_quiesce_ns()));
		was = s == State::Clear    ? KAOS_SUPPLY_END_CLEAR
		      : s == State::Pinned ? KAOS_SUPPLY_END_PINNED
		                           : KAOS_SUPPLY_END_BEGUN;
		return KAOS_OK;
	}
	static uint32_t done(const Pinned& supply, uint64_t& pages)
	{
		hwlife::Stopped what{};
		uint64_t token = 0;
		const Status s = Logic::done(k().index_of(*supply.obj), what, token);
		pages = s == Status::ok ? HwT::proved(what, token) : 0;
		return uint32_t(s);
	}

	// The work queue's.
	static hwlife::Went work_step(obj::ObjectHeader& o, hwlife::Until& until)
	{
		if (state(o) != State::Ending) {
			return hwlife::Went::Over; // it was queued once more than it had to be
		}
		return Logic::step(k().index_of(o), until);
	}

	// A lease that is Clear dies: its supplies have nothing to wait for from it.
	static void lease_gone(obj::ObjectHeader& o)
	{
		LeaseSlot& l = lease_of(o);
		for (;;) {
			Idx free = 0;
			{
				const GraphGuard g;
				if (l.bindings == 0) {
					return;
				}
				SupplyLinkSlot& at = link_slot(l.bindings);
				l.bindings = at.next_to;
				free = Logic::forget(at.from, false, k().index_of(o), World::pinned(l));
				slot(at.from).nbind -= free != 0;
			}
			drop(free);
		}
	}

  private:
	using Work = hw::Work<P>;
	using GraphGuard = hwlife::Graph<GraphWorld<W>>;
	using Guard = obj::TicketGuard<W>;

	static Kernel& k() { return P::objects(); }
	static SupplySlot& slot(Idx i) { return supply_of(k().header(kSupply, i)); }
	static SupplyLinkSlot& link_slot(Idx i) { return supply_link_of(k().header(kLink, i)); }
	static uint64_t koid_of(const obj::ObjectHeader& o) { return W::load(&o.koid, Order::relaxed); }

	struct World : GraphWorld<W> {
		struct Held {
			Pinned p;
			explicit operator bool() const { return p.obj != nullptr; }
		};
		static Held hold(obj::ObjectHeader& o)
		{
			Held h;
			(void)HwT::pin(o, obj::generation(W::load(&o.state, Order::relaxed)), h.p);
			return h;
		}
		static LeaseSlot& lease(Idx i) { return HwT::lease_slot(i); }
		static bool pinned(const LeaseSlot& l) { return W::load32(&l.pinned, Order::relaxed) != 0; }

		static hwlife::SupplyBody& supply(Idx i) { return slot(i).body; }
		static hwlife::SupplyLink& supply_link(Idx i) { return link_slot(i).link; }
		static hwlife::Ledger& ledger() { return Graph<W>::ledger(); }
		static bool lease_pinned(Idx i) { return pinned(lease(i)); }
		static bool lease_held(Idx i) { return HwT::state(lease(i)) == LeaseState::Held; }
		static bool lease_severing(Idx i) { return HwT::state(lease(i)) >= LeaseState::Severing; }
		static bool lease_clear(Idx i) { return HwT::state(lease(i)) == LeaseState::Clear; }
		static bool lease_add_supply(Idx i, uint64_t koid, Idx link)
		{
			SupplyLinkSlot& at = link_slot(link);
			if (slot(at.from).nbind == kSupplyLinks || !below(i, koid, false)) {
				return false;
			}
			(void)below(i, koid, true);
			slot(at.from).nbind++;
			at.next_to = std::exchange(lease(i).bindings, link);
			return true;
		}
		static Held hold_lease(Idx i) { return i != 0 ? hold(lease(i).header) : Held{}; }
		static Held hold_supply(Idx i) { return i != 0 ? hold(slot(i).header) : Held{}; }
		static void lease_ask(Idx i, uint64_t ns) { (void)HwT::ask(lease(i), ns); }
		static void lease_sever(Idx i) { HwT::force(lease(i)); }
		static void supply_work(Idx i) { Work::push(slot(i).header); }
		static void supply_post(Idx i, hwlife::SupplyEvent e)
		{
			SupplySlot& x = slot(i);
			typename Wait::Watchers to;
			const uint8_t told = e == hwlife::SupplyEvent::Ending  ? KAOS_WS_ENDING
			                     : e == hwlife::SupplyEvent::Clear ? KAOS_WS_CLEAR
			                                                       : KAOS_WS_PINNED;
			{
				const Guard g(&x.header.lock, obj::kRankObject);
				if (x.told >= told) {
					return; // it is over already
				}
				x.told = told;
				if (e == hwlife::SupplyEvent::Ending) {
					S::ktimer_arm(sched::TimerClass::Supply, x.header,
					              W::load(&x.body.deadline_ns, Order::relaxed));
				} else {
					(void)S::ktimer_cancel(sched::TimerClass::Supply, x.header);
				}
				Wait::watchers(x.header, kSupply, to);
			}
			Wait::post(to, told);
		}
		static uint64_t change_token() { return Work::token(); }
		static void changed() { Work::changed(); }
		static uint64_t now_ns() { return P::now_ns(); }

		// The lease and all below it have the supply, or `add` it. False: one of them has no room,
		// or they are more than a bounded walk may see.
		static bool below(Idx top, uint64_t koid, bool add)
		{
			uint32_t n = 0;
			for (Idx i = top; i != 0;) {
				if (++n > kSupplyLinks || !has(lease(i), koid, add)) {
					return false;
				}
				if (lease(i).first_child != 0) {
					i = lease(i).first_child;
					continue;
				}
				while (i != top && lease(i).next_sibling == 0) {
					i = lease(i).parent;
				}
				i = i != top ? lease(i).next_sibling : 0;
			}
			return true;
		}
		static bool has(LeaseSlot& l, uint64_t koid, bool add)
		{
			uint64_t* room = nullptr;
			for (uint64_t& s : l.supply_koid) {
				if (s == koid) {
					return true;
				}
				room = room == nullptr && s == 0 ? &s : room;
			}
			if (room != nullptr && add) {
				*room = koid;
			}
			return room != nullptr;
		}
	};
	using Logic = hwlife::Supplies<World>;

	static State state(obj::ObjectHeader& o)
	{
		const GraphGuard g;
		return supply_of(o).body.state;
	}

	template <class Slot>
	static Status make(uint32_t core, uint32_t owner, uint8_t kind, uint32_t rights, Pinned& out)
	{
		obj::ObjectHeader* o = nullptr;
		uint64_t gen = 0;
		const Status s = k().make(
		    kind, owner, [](obj::ObjectHeader& h) { HwT::template zero<Slot>(h); }, rights,
		    P::koids(core), 1, o, gen);
		if (s == Status::ok) {
			(void)HwT::pin(*o, gen, out); // nobody else can name it yet
		}
		return s;
	}
	static Status link(uint32_t core, uint32_t owner, Idx from, Idx& out)
	{
		Pinned made;
		const Status s = make<SupplyLinkSlot>(core, owner, kLink, 0, made);
		if (s == Status::ok) {
			supply_link_of(*made.obj).from = from;
			out = k().index_of(*made.obj);
		}
		return s;
	}
	static void drop(Idx link)
	{
		if (link != 0) {
			obj::ObjectHeader& o = link_slot(link).header;
			k().release_ref(o, obj::generation(W::load(&o.state, Order::relaxed)));
		}
	}
	// A place for one more dependent in each.
	static Status room(const Idx* parents, uint32_t n)
	{
		const GraphGuard g;
		for (uint32_t i = 0; i < n; i++) {
			if (slot(parents[i]).ndep == kSupplyLinks) {
				while (i-- != 0) {
					slot(parents[i]).ndep--;
				}
				return Status::limit;
			}
			slot(parents[i]).ndep++;
		}
		return Status::ok;
	}

	// A step of its teardown, its end over: off its leases, its dependents and its parents.
	static bool ends(obj::ObjectHeader& o)
	{
		SupplySlot& x = supply_of(o);
		if (state(o) < State::Clear || !Work::idle(o)) {
			return false;
		}
		const Idx self = k().index_of(o);
		for (uint32_t n = 0; x.body.bindings != 0 || x.body.dependents != 0; n++) {
			if (n == obj::kStepUnits) {
				return false;
			}
			Idx free = 0;
			{
				const GraphGuard g;
				const bool binding = x.body.bindings != 0;
				Idx& head = binding ? x.body.bindings : x.body.dependents;
				free = head;
				const hwlife::SupplyLink l = link_slot(free).link;
				head = l.next;
				if (l.to != 0) {
					if (binding) {
						unbind(HwT::lease_slot(l.to), free);
					} else {
						orphan(slot(l.to), self);
					}
				}
			}
			drop(free);
		}
		for (uint32_t i = 0; i < KAOS_SUPPLY_MAX_PARENTS; i++) {
			Idx free = 0;
			typename World::Held parent; // if it is not dying too: then nobody counts any more
			{
				const GraphGuard g;
				if (std::exchange(x.parent_gen[i], 0) != 0) {
					free = Logic::forget(x.parent[i], true, self, x.body.state == State::Pinned);
					slot(x.parent[i]).ndep -= free != 0;
					parent = World::hold(slot(x.parent[i]).header);
				}
			}
			drop(free);
			if (parent) {
				k().release_ref(*parent.p.obj, parent.p.gen);
			}
		}
		Wait::source_ends(o);
		return true;
	}
	// Under G.
	static void unbind(LeaseSlot& l, Idx link)
	{
		Idx* at = &l.bindings;
		while (*at != link) {
			at = &link_slot(*at).next_to;
		}
		*at = link_slot(link).next_to;
	}
	static void orphan(SupplySlot& x, Idx parent)
	{
		for (uint32_t i = 0; i < KAOS_SUPPLY_MAX_PARENTS; i++) {
			if (x.parent[i] == parent) {
				x.parent_gen[i] = 0;
			}
		}
	}
};

} // namespace kaos::core::hw
