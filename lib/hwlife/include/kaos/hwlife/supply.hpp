// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Supplies (LLD-02.6 §4.9, spike S8): clocks, power domains and resets, the leases bound to them
// and the supplies that depend on them. A supply ENDS in order, so that its provider can cut it:
// the supplies that depend on it first, then every lease bound to it is asked, waited for until the
// deadline, and severed. Only when all of them are Clear, every translation of every core included,
// is the supply Clear, and the provider told.
//
// The end is a JOB, whose place is in the supply: step() does a bounded part of it, on whatever
// thread its world gives it to, one at a time.
//
// A lease or a supply may be ended from two sides at once. Whoever comes second waits for what the
// first began. For that a lease binds whatever state it is in: a provider that was refused one that
// is being severed would cut with nothing to wait for, under a live translation (S8's F7).
//
// The lists change under G while their supply is Live. From its end on they are the job's, and keep
// their links: one whose lease or supply is no more is EMPTY (forget()), and as good as Clear.
#pragma once

#include "quarantine.hpp"
#include "world.hpp"

#include <kaos/object/object.hpp>
#include <utility>

namespace kaos::hwlife {

using Status = object::Status;
using Idx = std::uint32_t; // 0: none

enum class SupplyState : std::uint8_t { Live, Ending, Clear, Pinned };
enum class Phase : std::uint8_t { EndDependents, AwaitDependents, Ask, Await, Sever };

struct SupplyBody {
	std::uint64_t koid;
	std::uint64_t deadline_ns; // of its end
	std::uint64_t stop_token;  // of its cut, once it is Clear
	Idx parent[4];             // fixed when it is made, so there is no cycle
	Idx bindings, dependents;  // the first link of each
	Idx cursor;                // the job's: the next link
	std::uint8_t nparents;
	SupplyState state;
	Phase phase;
	bool pinned; // something under it cannot be ended
	bool forced; // the deadline has passed
	std::uint8_t reserved[7];
};
static_assert(sizeof(SupplyBody) == 64);

// From a supply to a lease that is bound to it, or to a supply that depends on it; 0: empty.
struct SupplyLink {
	Idx to;
	Idx next;
};

enum class SupplyEvent : std::uint8_t { Ending, Clear, Pinned };

// The leases are the world's. `i` is a supply's index, a link's or a lease's. hold_lease() and
// hold_supply(), under G, keep what a link leads to there for as long as what they give is; that is
// false if it is dying, and so ends itself.
template <class W>
concept SupplyWorld = GraphWorld<W> && requires(Idx i, std::uint64_t n, SupplyEvent e) {
	{ W::supply(i) } -> std::same_as<SupplyBody&>;
	{ W::supply_link(i) } -> std::same_as<SupplyLink&>;
	{ W::ledger() } -> std::same_as<Ledger&>;
	// A foreign processor's: nothing here can end it.
	{ W::lease_pinned(i) } -> std::same_as<bool>;
	{ W::lease_held(i) } -> std::same_as<bool>;
	{ W::lease_severing(i) } -> std::same_as<bool>; // or Clear
	{ W::lease_clear(i) } -> std::same_as<bool>;
	// Under G: it and all below it depend on the supply `n`, by that link. False: one has as many
	// as it can.
	{ W::lease_add_supply(i, n, i) } -> std::same_as<bool>;
	static_cast<bool>(W::hold_lease(i));
	static_cast<bool>(W::hold_supply(i));
	// Held, and with no lock.
	{ W::lease_ask(i, n) } -> std::same_as<void>; // to be ended by then, if nobody has asked
	{ W::lease_sever(i) } -> std::same_as<void>;  // begins, unless it has
	{ W::supply_work(i) } -> std::same_as<void>;  // its job is to be run
	{ W::supply_post(i, e) } -> std::same_as<void>;
	// Moves on when a lease becomes Clear or a supply is over.
	{ W::change_token() } -> std::same_as<std::uint64_t>;
	{ W::changed() } -> std::same_as<void>;
	{ W::now_ns() } -> std::same_as<std::uint64_t>;
};

// The models' controls (S8).
struct SupplyFlaws {
	bool take_unwaited = false;      // F1: a lease that another is severing is over
	bool over_before_take = false;   // F2: Clear when the leases have been asked
	bool dependents_skipped = false; // F3
	bool binds_ending = false;       // F4
	bool dependent_unwaited = false; // F6: a dependent that another is ending is over
	bool severed_refused = false;    // F7: a lease that is not Held cannot be bound
	bool token_late = false;         // the change token is read after what it guards
	bool stop_at_end = false;        // the cut's token is taken as the end begins
};
template <class W> consteval SupplyFlaws supply_flaws_of()
{
	if constexpr (requires { W::supply_flaws; }) {
		return W::supply_flaws;
	} else {
		return {};
	}
}

enum class Went : std::uint8_t {
	On,    // there is more to do
	Waits, // for the change token to move on, or for the time
	Over,
};
struct Until {
	std::uint64_t token = 0;
	std::uint64_t ns = ~std::uint64_t{0};
};

template <SupplyWorld W> class Supplies
{
  public:
	// `s`, which nobody else has yet, depends on `parents`, by a link each. Revoked: one of them
	// has begun to end, and what an end sees at its beginning is all there will be.
	static Status create(Idx s, std::uint64_t koid, std::span<const Idx> parents,
	                     std::span<const Idx> links)
	{
		SupplyBody& x = W::supply(s);
		if (parents.size() > std::size(x.parent) || links.size() != parents.size()) {
			return Status::limit;
		}
		const Graph<W> g;
		for (const Idx p : parents) {
			if (W::supply(p).state != SupplyState::Live) {
				return Status::revoked;
			}
		}
		x = {};
		x.koid = koid;
		for (std::size_t i = 0; i < parents.size(); i++) {
			x.parent[x.nparents++] = parents[i];
			push(W::supply(parents[i]).dependents, links[i], s);
		}
		return Status::ok;
	}

	// `link` is the binding's from then on, unless they were bound already.
	static Status bind(Idx s, Idx lease, Idx link, bool& linked)
	{
		linked = false;
		SupplyBody& x = W::supply(s);
		const Graph<W> g;
		if (x.state != SupplyState::Live && !kFlaws.binds_ending) {
			return Status::revoked;
		}
		if (kFlaws.severed_refused && !W::lease_held(lease)) {
			return Status::revoked;
		}
		for (Idx i = x.bindings; i != 0; i = W::supply_link(i).next) {
			if (W::supply_link(i).to == lease) {
				return Status::ok;
			}
		}
		if (!W::lease_add_supply(lease, x.koid, link)) {
			return Status::limit;
		}
		push(x.bindings, link, lease);
		linked = true;
		return Status::ok;
	}

	// Its end begins, once. What it was before.
	static SupplyState end(Idx s, std::uint64_t deadline_ns)
	{
		SupplyBody& x = W::supply(s);
		{
			const Graph<W> g;
			if (x.state != SupplyState::Live) {
				return x.state;
			}
			begin(x, deadline_ns);
		}
		begun(s);
		return SupplyState::Live;
	}
	// Its provider is no more: its end begins, and nobody is waited for.
	static void abandon(Idx s, std::uint64_t now_ns)
	{
		if (end(s, now_ns) == SupplyState::Ending) {
			W::store(&W::supply(s).deadline_ns, now_ns, Order::relaxed);
			W::supply_work(s);
		}
	}

	// Under G: what `to` names, a lease or a dependent of `s`, is over and will be no more. The
	// link that is free now, or 0: the end of `s` has it, and it is empty. A foreign processor runs
	// on when its lease is gone, so `s` is never to be cut again.
	static Idx forget(Idx s, bool dependent, Idx to, bool pinned)
	{
		SupplyBody& x = W::supply(s);
		x.pinned = x.pinned || pinned;
		for (Idx* at = dependent ? &x.dependents : &x.bindings; *at != 0;
		     at = &W::supply_link(*at).next) {
			const Idx link = *at;
			if (W::supply_link(link).to != to) {
				continue;
			}
			if (x.state == SupplyState::Live) {
				*at = W::supply_link(link).next;
				return link;
			}
			W::supply_link(link).to = 0;
			return 0;
		}
		return 0;
	}

	// A part of the end. `until`: for Went::Waits. Its token is from before the conditions were
	// looked at, so what changes after that is not missed.
	static Went step(Idx s, Until& until)
	{
		SupplyBody& x = W::supply(s);
		switch (x.phase) {
		case Phase::EndDependents:
			if (x.cursor != 0) {
				Idx child = 0;
				const auto held = [&] {
					const Graph<W> g;
					const SupplyLink& l = W::supply_link(x.cursor);
					x.cursor = l.next;
					child = l.to != 0 && W::supply(l.to).state == SupplyState::Live ? l.to : 0;
					auto h = W::hold_supply(child);
					if (static_cast<bool>(h)) {
						begin(W::supply(child), deadline(x));
					}
					return h;
				}();
				if (static_cast<bool>(held)) {
					begun(child);
				}
				return Went::On;
			}
			enter(x, Phase::AwaitDependents, x.dependents);
			[[fallthrough]];
		case Phase::AwaitDependents:
			if (!all_over(x, until)) {
				return Went::Waits;
			}
			enter(x, Phase::Ask, x.bindings);
			[[fallthrough]];
		case Phase::Ask:
			if (x.cursor != 0) {
				next_lease(x, [&](Idx lease) { W::lease_ask(lease, deadline(x)); });
				return Went::On;
			}
			enter(x, Phase::Await, x.bindings);
			if (kFlaws.over_before_take) {
				return finish(s, x);
			}
			[[fallthrough]];
		case Phase::Await:
			if (all_clear(x, until)) {
				return finish(s, x);
			}
			if (x.forced || W::now_ns() < deadline(x)) {
				return Went::Waits;
			}
			x.forced = true;
			enter(x, Phase::Sever, x.bindings);
			return Went::On;
		case Phase::Sever:
			if (x.cursor != 0) {
				next_lease(x, [](Idx lease) { W::lease_sever(lease); });
				return Went::On;
			}
			enter(x, Phase::Await, x.bindings);
			return Went::On;
		}
		return Went::Over;
	}

	// The provider has cut it. `token`: the frames of the dead that this proves are free, by
	// Quarantine::proved. Busy: it is not over; invalid: it is Pinned, and MUST stay on.
	static Status done(Idx s, Stopped& what, std::uint64_t& token)
	{
		const SupplyBody& x = W::supply(s);
		const Graph<W> g;
		if (x.state != SupplyState::Clear) {
			return x.state == SupplyState::Pinned ? Status::invalid : Status::busy;
		}
		what = cut(x);
		token = x.stop_token;
		return Status::ok;
	}

  private:
	static constexpr SupplyFlaws kFlaws = supply_flaws_of<W>();

	static Stopped cut(const SupplyBody& x) { return {Stopped::By::Supply, x.koid}; }
	static void push(Idx& head, Idx link, Idx to)
	{
		W::supply_link(link) = {to, std::exchange(head, link)};
	}
	// Under G.
	static void begin(SupplyBody& x, std::uint64_t deadline_ns)
	{
		x.state = SupplyState::Ending;
		W::store(&x.deadline_ns, deadline_ns, Order::relaxed);
		x.phase = kFlaws.dependents_skipped ? Phase::Ask : Phase::EndDependents;
		x.cursor = kFlaws.dependents_skipped ? x.bindings : x.dependents;
		if (kFlaws.stop_at_end) {
			x.stop_token = Quarantine<W>::begin_locked(W::ledger(), cut(x));
		}
	}
	static void begun(Idx s)
	{
		W::supply_post(s, SupplyEvent::Ending);
		W::supply_work(s);
	}
	static std::uint64_t deadline(const SupplyBody& x)
	{
		return W::load(&x.deadline_ns, Order::relaxed);
	}
	// The lease of the link at the cursor, if it is there and can be ended.
	template <class Fn> static void next_lease(SupplyBody& x, Fn&& what)
	{
		Idx lease = 0;
		const auto held = [&] {
			const Graph<W> g;
			const SupplyLink& l = W::supply_link(x.cursor);
			x.cursor = l.next;
			if (l.to != 0 && W::lease_pinned(l.to)) {
				x.pinned = true;
			} else {
				lease = l.to;
			}
			return W::hold_lease(lease);
		}();
		if (static_cast<bool>(held)) {
			what(lease);
		}
	}
	static void enter(SupplyBody& x, Phase p, Idx first)
	{
		x.phase = p;
		x.cursor = first;
	}

	// What is over stays so: the cursor stands at the first that is not.
	static bool all_over(SupplyBody& x, Until& until)
	{
		if (x.cursor == 0) {
			return true;
		}
		if (!kFlaws.token_late) {
			until = {.token = W::change_token()};
		}
		bool over = true;
		{
			const Graph<W> g;
			for (; over && x.cursor != 0;
			     x.cursor = over ? W::supply_link(x.cursor).next : x.cursor) {
				const Idx to = W::supply_link(x.cursor).to;
				if (to == 0) {
					continue;
				}
				const SupplyState st = W::supply(to).state;
				x.pinned = x.pinned || st == SupplyState::Pinned;
				over = st >= SupplyState::Clear || kFlaws.dependent_unwaited;
			}
		}
		if (kFlaws.token_late) {
			until = {.token = W::change_token()};
		}
		return over;
	}
	static bool all_clear(SupplyBody& x, Until& until)
	{
		if (x.cursor == 0) {
			return true;
		}
		const std::uint64_t by = x.forced ? ~std::uint64_t{0} : deadline(x);
		if (!kFlaws.token_late) {
			until = {.token = W::change_token(), .ns = by};
		}
		{
			const Graph<W> g;
			while (x.cursor != 0) {
				const SupplyLink& l = W::supply_link(x.cursor);
				if (l.to != 0 && !W::lease_pinned(l.to) && !W::lease_clear(l.to) &&
				    !(kFlaws.take_unwaited && W::lease_severing(l.to))) {
					break;
				}
				x.cursor = l.next;
			}
		}
		if (kFlaws.token_late) {
			until = {.token = W::change_token(), .ns = by};
		}
		return x.cursor == 0;
	}

	// All below it is over, and every stream of its leases ended or in quarantine. The provider
	// cuts after this, so the cut is asked for after each of their deaths, and those that the end
	// itself brought about are among them.
	static Went finish(Idx s, SupplyBody& x)
	{
		bool pinned = false;
		{
			const Graph<W> g;
			pinned = x.pinned;
			x.state = pinned ? SupplyState::Pinned : SupplyState::Clear;
			if (!pinned && !kFlaws.stop_at_end) {
				x.stop_token = Quarantine<W>::begin_locked(W::ledger(), cut(x));
			}
		}
		W::supply_post(s, pinned ? SupplyEvent::Pinned : SupplyEvent::Clear);
		W::changed();
		return Went::Over;
	}
};

} // namespace kaos::hwlife
