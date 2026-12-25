// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Doorbells (LLD-02.9 §4.6): the right to raise some bits of a signal, and nothing else of it.
//
// A doorbell has two handles from the start. The MANAGER's is a source, and learns when the last
// RINGER has gone, however it went: that is a kept state, so whoever watches later is told as well.
// The signal may be destroyed before its doorbells, and another made in its place: a ring names
// the one it was made for.
#pragma once

#include "wait.hpp"

namespace kaos::core::wait {

inline constexpr uint8_t kPeerGone = 1 << 0; // dflags

// §3.4. What it raises never changes; the watch list and flags are under its lock.
struct alignas(64) DoorbellSlot {
	obj::ObjectHeader header;
	uint32_t sig_index;
	uint32_t side; // holders of SIGNAL
	uint64_t sig_gen;
	uint64_t bits;
	Idx watch_head;
	uint8_t watch_count;
	uint8_t dflags;
	uint8_t reserved[34];
};
static_assert(sizeof(DoorbellSlot) == 128 && offsetof(DoorbellSlot, sig_gen) == 72 &&
              offsetof(DoorbellSlot, watch_head) == 88 && offsetof(DoorbellSlot, dflags) == 93);

inline DoorbellSlot& doorbell_of(obj::ObjectHeader& o)
{
	return reinterpret_cast<DoorbellSlot&>(o);
}

struct BellFlaws {
	bool gone_unkept = false;      // the last ringer's end is posted, and not remembered
	bool post_before_gone = false; // posted first, remembered after
	bool ring_any = false;         // a ring raises whatever signal is in the slot now
	bool manager_rings = false;    // the maker's handle counts as a ringer
	bool manager_kept = false;     // the maker's handle cannot be sent
};
template <class W> consteval BellFlaws bell_flaws_of()
{
	if constexpr (requires { W::bell_flaws; }) {
		return W::bell_flaws;
	} else {
		BellFlaws f{};
#ifdef KAOS_BELL_FLAW_GONE_UNKEPT
		f.gone_unkept = true;
#endif
#ifdef KAOS_BELL_FLAW_RING_ANY
		f.ring_any = true;
#endif
#ifdef KAOS_BELL_FLAW_MANAGER_RINGS
		f.manager_rings = true;
#endif
#ifdef KAOS_BELL_FLAW_MANAGER_KEPT
		f.manager_kept = true;
#endif
		return f;
	}
}

template <WaitPlatform P, class S = sched::Scheduler<P>> class Doorbell
{
  public:
	using W = typename P::W;
	using Order = sync::Order;
	using Status = obj::Status;
	using Wait = wait::Wait<P, S>;
	using Kernel = typename Wait::Kernel;
	using Pinned = typename Kernel::Pinned;

	static constexpr uint32_t kManager =
	    uint32_t{KAOS_RIGHT_MANAGE} |
	    (bell_flaws_of<W>().manager_kept ? 0 : uint32_t{KAOS_RIGHT_GRANT}) | KAOS_RIGHT_INSPECT |
	    KAOS_RIGHT_DESTROY;
	static constexpr uint32_t kRinger = uint32_t{KAOS_RIGHT_SIGNAL} | KAOS_RIGHT_GRANT;

	static void init()
	{
		object::Kinds<W>::ops[uint8_t(obj::Kind::doorbell)] = {
		    .counted_right = KAOS_RIGHT_SIGNAL,
		    .side = [](obj::ObjectHeader& o) { return &doorbell_of(o).side; },
		    .on_side_zero = last_ringer_gone,
		    .teardown_step = ends,
		};
		Wait::sources[uint8_t(obj::Kind::doorbell)] = {
		    .right = KAOS_RIGHT_MANAGE,
		    .head = [](obj::ObjectHeader& o) { return &doorbell_of(o).watch_head; },
		    .count = [](obj::ObjectHeader& o) { return &doorbell_of(o).watch_count; },
		    .now =
		        [](obj::ObjectHeader& o) {
			        return (doorbell_of(o).dflags & kPeerGone) != 0 ? uint64_t{KAOS_WS_PEER_GONE}
					                                                : 0;
		        },
		};
	}

	// A bell for `bits` of the pinned signal, with a handle of each sort in `into`: both or none.
	static Status create(uint32_t core, uint32_t owner, const Pinned& sig, uint64_t bits,
	                     obj::CapTable& into, uint64_t& manager, uint64_t& ringer)
	{
		if (bits == 0) {
			return Status::invalid;
		}
		uint32_t slots[2];
		uint32_t have = 0;
		Status s = obj::table_reserve<W>(into, slots, have, 2);
		if (s == Status::ok) {
			s = k().add_ref(*sig.obj);
		}
		if (s != Status::ok) {
			obj::table_unreserve<W>(into, slots, have);
			return s;
		}
		obj::ObjectHeader* o = nullptr;
		uint64_t gen = 0;
		s = k().make(
		    uint8_t(obj::Kind::doorbell), owner,
		    [&](obj::ObjectHeader& h) {
			    auto* w = reinterpret_cast<uint64_t*>(&h);
			    for (uint32_t i = obj::kHeaderBytes / 8; i < sizeof(DoorbellSlot) / 8; i++) {
				    W::store(&w[i], 0, Order::relaxed);
			    }
			    DoorbellSlot& d = doorbell_of(h);
			    d.sig_index = k().index_of(*sig.obj);
			    d.sig_gen = sig.gen;
			    d.bits = bits;
		    },
		    kRinger, P::koids(core), 2, o, gen);
		if (s != Status::ok) {
			k().release_named(*sig.obj, sig.gen, false);
			obj::table_unreserve<W>(into, slots, have);
			return s;
		}
		if constexpr (kFlaws.manager_rings) {
			(void)k().side_add(*o);
		}
		const uint64_t koid = W::load(&o->koid, Order::relaxed);
		const uint8_t kind = uint8_t(obj::Kind::doorbell);
		const uint32_t index = k().index_of(*o);
		const obj::Named what[2] = {{kind, index, gen, kManager, koid},
		                            {kind, index, gen, kRinger, koid}};
		uint64_t h[2];
		obj::table_fill<W>(into, slots, have, what, 2, h);
		manager = h[0];
		ringer = h[1];
		return Status::ok;
	}
	// What cap_info says of it: KAOS_WS_PEER_GONE once the last ringer has gone.
	static uint64_t state_of(obj::ObjectHeader& o)
	{
		const Guard g(&o.lock, obj::kRankObject);
		return (doorbell_of(o).dflags & kPeerGone) != 0 ? uint64_t{KAOS_WS_PEER_GONE} : 0;
	}
	// The caller holds a pin on the doorbell.
	static uint32_t ring(DoorbellSlot& d)
	{
		obj::ObjectHeader& o = k().header(uint8_t(obj::Kind::signal), d.sig_index);
		const uint64_t gen =
		    kFlaws.ring_any ? obj::generation(W::load(&o.state, Order::relaxed)) : d.sig_gen;
		Pinned sig;
		obj::Resolved r{};
		r.kind = uint8_t(obj::Kind::signal);
		r.index = d.sig_index;
		r.gen = gen;
		Status s;
		while ((s = k().pin_named(r, sig)) == Status::limit) {
		} // pins last one step
		return s == Status::ok ? Wait::raise(signal_of(*sig.obj), d.bits) : uint32_t{KAOS_DEAD};
	}

  private:
	using Guard = obj::TicketGuard<W>;
	static constexpr BellFlaws kFlaws = bell_flaws_of<W>();

	static Kernel& k() { return P::objects(); }

	static void last_ringer_gone(obj::ObjectHeader& o)
	{
		typename Wait::Watchers to;
		if constexpr (kFlaws.post_before_gone) {
			{
				const Guard g(&o.lock, obj::kRankObject);
				Wait::watchers(o, uint8_t(obj::Kind::doorbell), to);
			}
			Wait::post(to, KAOS_WS_PEER_GONE);
		}
		{
			const Guard g(&o.lock, obj::kRankObject);
			doorbell_of(o).dflags |= kFlaws.gone_unkept ? uint8_t{0} : kPeerGone;
			Wait::watchers(o, uint8_t(obj::Kind::doorbell), to);
		}
		if constexpr (!kFlaws.post_before_gone) {
			Wait::post(to, KAOS_WS_PEER_GONE);
		}
	}
	static bool ends(obj::ObjectHeader& o)
	{
		const DoorbellSlot& d = doorbell_of(o);
		Wait::source_ends(o);
		k().release_named(k().header(uint8_t(obj::Kind::signal), d.sig_index), d.sig_gen, false);
		return true;
	}
};

} // namespace kaos::core::wait
