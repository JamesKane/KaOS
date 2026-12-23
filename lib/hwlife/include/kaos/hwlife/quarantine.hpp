// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The frames of a dead driver (LLD-02.6 §4.8). Nothing confines the device of a `Direct` stream, so
// when its driver dies it may still be writing to the frames it was lent. They stay out of use
// until a stop of the device is proved that was ASKED FOR AFTER THE DEATH: a device takes its
// register writes in order, so it can acknowledge an earlier stop and then apply the dead driver's
// last programming (spike S6).
//
// TWO QUESTIONS, two words. `decide` says who came first, the driver's own end of the stream or its
// death, and nothing else. A record in the ledger says that a death won, and `begun` whether a stop
// has been asked for since.
//
// A stop is a TOKEN: begin() gives one, before the device is asked, and marks the records there
// are; proved() takes those that were marked by then. A supply's cut is a stop of all behind it,
// and its token is taken when the supply is over (supply.hpp).
#pragma once

#include "world.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace kaos::hwlife {

inline constexpr std::uint64_t kDecideDead = 1, kDecideEnded = 2;
inline constexpr std::uint32_t kLeaseSupplies = 4;

// One dead stream's frames.
struct QRecord {
	std::uint64_t device_id;
	std::uint64_t begun; // the first stop asked for since the death, 0: none
	std::uint64_t lease_koid;
	std::uint64_t supply_koid[kLeaseSupplies]; // what its lease depended on, 0: nothing
	std::uint64_t table;                       // the frame of its attachments
	std::uint64_t pages;
	std::uint64_t domain_koid;
	std::uint64_t used;
};
static_assert(sizeof(QRecord) == 88);

// All of it under G, but that a report may read `lost_pages` without.
struct Ledger {
	std::span<QRecord> records;
	std::uint64_t stop_seq = 0;   // the last token
	std::uint64_t lost_pages = 0; // in quarantine now, with a record or without
};

// What a stop stops.
struct Stopped {
	enum class By : std::uint8_t { Device, Supply } by;
	std::uint64_t id; // a device_id, or a supply's koid
};

// The models' controls (S6).
struct QuarantineFlaws {
	bool free_at_death = false; // the frames of a dead driver are given back at once
	bool stale_stop = false;    // a death takes the last stop that was asked for as its own
	bool begun_ignored = false; // whatever stop is proved after a death counts
	bool taken_twice = false;   // a record stays when it is taken
	bool end_ignored = false;   // a death does not look whether the driver had ended the stream
};
template <class W> consteval QuarantineFlaws quarantine_flaws_of()
{
	if constexpr (requires { W::quarantine_flaws; }) {
		return W::quarantine_flaws;
	} else {
		return {};
	}
}

template <GraphWorld W> class Quarantine
{
  public:
	// The driver ends the stream itself: its device is quiet.
	static void ended(std::uint64_t& decide)
	{
		(void)W::fetch_or(&decide, kDecideEnded, Order::acq_rel);
	}
	// The stream's teardown, once. True: the death won, and the device may still write to what the
	// stream has on loan, which goes to keep().
	static bool died(std::uint64_t& decide)
	{
		const std::uint64_t old = W::fetch_or(&decide, kDecideDead, Order::acq_rel);
		return ((old & kDecideEnded) == 0 || kFlaws.end_ignored) && !kFlaws.free_at_death;
	}

	// The frames of `r`, whose `begun` and `used` are not read, are lost until a stop is proved.
	// False: there is no record left for them, and they are lost for good.
	static bool keep(Ledger& q, const QRecord& r)
	{
		const Graph<W> g;
		return keep_locked(q, r);
	}
	static bool keep_locked(Ledger& q, const QRecord& r)
	{
		add(q.lost_pages, r.pages);
		for (QRecord& at : q.records) {
			if (get(at.used) != 0) {
				continue;
			}
			at.device_id = r.device_id;
			at.lease_koid = r.lease_koid;
			for (std::uint32_t i = 0; i < kLeaseSupplies; i++) {
				at.supply_koid[i] = r.supply_koid[i];
			}
			at.table = r.table;
			at.pages = r.pages;
			at.domain_koid = r.domain_koid;
			set(at.begun, kFlaws.stale_stop ? get(q.stop_seq) : 0);
			set(at.used, 1);
			return true;
		}
		return false;
	}

	// Before the device is asked to stop: the stop's token.
	static std::uint64_t begin(Ledger& q, const Stopped& s)
	{
		const Graph<W> g;
		return begin_locked(q, s);
	}
	static std::uint64_t begin_locked(Ledger& q, const Stopped& s)
	{
		const std::uint64_t t = get(q.stop_seq) + 1;
		set(q.stop_seq, t);
		for (QRecord& r : q.records) {
			if (get(r.used) != 0 && matches(r, s) && get(r.begun) == 0) {
				set(r.begun, t);
			}
		}
		return t;
	}

	// The device has acknowledged the stop `t`: the next record from `at` on that this frees. It is
	// off the ledger, and its frames are the caller's. False: that was all.
	static bool proved(Ledger& q, const Stopped& s, std::uint64_t t, std::uint32_t& at,
	                   QRecord& out)
	{
		const Graph<W> g;
		if (t > get(q.stop_seq)) {
			return false; // no such stop
		}
		for (; at < q.records.size(); at++) {
			QRecord& r = q.records[at];
			if (get(r.used) == 0 || !matches(r, s)) {
				continue;
			}
			const std::uint64_t begun = get(r.begun);
			if (!kFlaws.begun_ignored && (begun == 0 || begun > t)) {
				continue;
			}
			if (!kFlaws.taken_twice) {
				set(r.used, 0);
			}
			add(q.lost_pages, std::uint64_t{0} - r.pages);
			out = r;
			at++;
			return true;
		}
		return false;
	}

  private:
	static constexpr QuarantineFlaws kFlaws = quarantine_flaws_of<W>();

	static std::uint64_t get(const std::uint64_t& w) { return W::load(&w, Order::relaxed); }
	static void set(std::uint64_t& w, std::uint64_t v) { W::store(&w, v, Order::relaxed); }
	static void add(std::uint64_t& w, std::uint64_t n) { set(w, get(w) + n); }
	static bool matches(const QRecord& r, const Stopped& s)
	{
		if (s.by == Stopped::By::Device) {
			return r.device_id == s.id;
		}
		for (const std::uint64_t k : r.supply_koid) {
			if (k == s.id) {
				return s.id != 0;
			}
		}
		return false;
	}
};

} // namespace kaos::hwlife
