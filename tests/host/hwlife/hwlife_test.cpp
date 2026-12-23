// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// lib/hwlife on the host (LLD-02.6 §8.1): what the models of H-1 and H-2 leave out because one
// record and one lease show their races: several records, the tokens of two devices, a full ledger,
// a supply's cut as a stop, the limits and the statuses.
#include <array>
#include <kaos/hwlife/supply.hpp>
#include <kaos/ktest/ktest.hpp>
#include <kaos/sync/native_world.hpp>
#include <utility>
#include <vector>

using namespace kaos::hwlife;
using std::uint32_t;
using std::uint64_t;

namespace {

enum class LeaseIs : std::uint8_t { Held, Quiescing, Clear };
struct Lease {
	LeaseIs state;
	bool pinned;
	uint64_t asked_by; // the deadline it was told
	std::vector<uint64_t> supplies;
};
struct Machine {
	std::array<SupplyBody, 8> supply{};
	std::array<SupplyLink, 32> link{};
	std::array<Lease, 8> lease{};
	std::array<QRecord, 4> records{};
	Ledger ledger{};
	std::vector<Idx> jobs;
	std::vector<std::pair<Idx, SupplyEvent>> posts;
	uint64_t token = 1, now = 0;
	uint32_t links = 0;
	bool held = false;
};
Machine g;

struct HostWorld : kaos::sync::NativeWorld {
	static void lock_graph() { g.held = !std::exchange(g.held, true); }
	static void unlock_graph() { g.held = false; }
	static SupplyBody& supply(Idx i) { return g.supply[i]; }
	static SupplyLink& supply_link(Idx i) { return g.link[i]; }
	static Ledger& ledger() { return g.ledger; }
	static bool lease_pinned(Idx i) { return g.lease[i].pinned; }
	static bool lease_held(Idx i) { return g.lease[i].state == LeaseIs::Held; }
	static bool lease_severing(Idx i) { return g.lease[i].state == LeaseIs::Clear; }
	static bool lease_clear(Idx i) { return g.lease[i].state == LeaseIs::Clear; }
	static bool hold_supply(Idx i) { return i != 0; }
	static bool hold_lease(Idx i) { return i != 0; }
	static bool lease_add_supply(Idx i, uint64_t koid, Idx)
	{
		if (g.lease[i].supplies.size() == kLeaseSupplies) {
			return false;
		}
		g.lease[i].supplies.push_back(koid);
		return true;
	}
	static void lease_ask(Idx i, uint64_t by)
	{
		if (g.lease[i].state == LeaseIs::Held) {
			g.lease[i].state = LeaseIs::Quiescing;
			g.lease[i].asked_by = by;
		}
	}
	static void lease_sever(Idx i)
	{
		g.lease[i].state = LeaseIs::Clear;
		changed();
	}
	static void supply_work(Idx i) { g.jobs.push_back(i); }
	static void supply_post(Idx i, SupplyEvent e) { g.posts.emplace_back(i, e); }
	static uint64_t change_token() { return g.token; }
	static void changed() { g.token++; }
	static uint64_t now_ns() { return g.now; }
};
using Q = Quarantine<HostWorld>;
using S = Supplies<HostWorld>;

void begin()
{
	g = {};
	g.ledger.records = g.records;
}
constexpr Stopped device(uint64_t id)
{
	return {Stopped::By::Device, id};
}
bool keep(uint64_t dev, uint64_t pages, uint64_t supply = 0)
{
	QRecord r{};
	r.device_id = dev;
	r.pages = pages;
	r.supply_koid[1] = supply;
	return Q::keep(g.ledger, r);
}
// The pages that `t` frees.
uint64_t freed(const Stopped& s, uint64_t t)
{
	uint64_t n = 0;
	uint32_t at = 0;
	QRecord r{};
	while (Q::proved(g.ledger, s, t, at, r)) {
		n += r.pages;
	}
	return n;
}
Status bind(Idx s, Idx lease)
{
	bool linked = false;
	return S::bind(s, lease, ++g.links, linked);
}
Status create(Idx s, std::vector<Idx> parents)
{
	std::vector<Idx> links(parents.size());
	for (Idx& l : links) {
		l = ++g.links;
	}
	return S::create(s, 100 + s, parents, links);
}
// Runs the jobs until all of them wait or are over.
void work()
{
	for (bool on = true; on;) {
		on = false;
		for (std::size_t i = 0; i < g.jobs.size();) {
			Until until;
			const Went w = S::step(g.jobs[i], until);
			on = on || w != Went::Waits;
			if (w == Went::Over) {
				g.jobs.erase(g.jobs.begin() + std::ptrdiff_t(i));
			} else {
				i++;
			}
		}
	}
}
bool posted(Idx s, SupplyEvent e)
{
	for (const auto& p : g.posts) {
		if (p == std::pair{s, e}) {
			return true;
		}
	}
	return false;
}

} // namespace

KTEST_CASE(quarantine, two_devices)
{
	begin();
	CHECK(keep(1, 10) && keep(2, 20));
	const uint64_t a = Q::begin(g.ledger, device(1));
	CHECK(keep(1, 40)); // it died after that stop was asked for
	CHECK_MSG(freed(device(2), a) == 0, "a stop of one device freed another's frames");
	CHECK_MSG(freed(device(1), a + 1) == 0, "a stop that nobody asked for");
	CHECK(freed(device(1), a) == 10 && g.ledger.lost_pages == 60);
	CHECK(freed(device(1), a) == 0);
	// Of two stops after it, either will do.
	const uint64_t b = Q::begin(g.ledger, device(1)), c = Q::begin(g.ledger, device(1));
	CHECK(b < c && freed(device(1), c) == 40);
	CHECK(freed(device(2), Q::begin(g.ledger, device(2))) == 20 && g.ledger.lost_pages == 0);
}
KTEST_CASE(quarantine, full)
{
	begin();
	for (uint64_t i = 0; i < g.records.size(); i++) {
		CHECK(keep(1, 1));
	}
	CHECK_MSG(!keep(1, 8) && g.ledger.lost_pages == 12, "frames without a record are not counted");
	CHECK(freed(device(1), Q::begin(g.ledger, device(1))) == 4);
	CHECK_MSG(g.ledger.lost_pages == 8, "frames that nothing can free are not lost");
	CHECK(keep(1, 1)); // there is room again
}
KTEST_CASE(quarantine, decide)
{
	uint64_t word = 0;
	Q::ended(word);
	CHECK(!Q::died(word));
	word = 0;
	CHECK(Q::died(word));
	Q::ended(word); // too late, and nobody looks
	CHECK(word == (kDecideDead | kDecideEnded));
}

KTEST_CASE(supply, bindings)
{
	begin();
	for (Idx s = 1; s <= 5; s++) {
		CHECK(create(s, {}) == Status::ok);
	}
	bool linked = true;
	CHECK(bind(1, 1) == Status::ok);
	CHECK(S::bind(1, 1, 31, linked) == Status::ok && !linked);
	CHECK(bind(2, 1) == Status::ok && bind(3, 1) == Status::ok && bind(4, 1) == Status::ok);
	CHECK_MSG(bind(5, 1) == Status::limit, "a lease with more supplies than it can note");
	CHECK(g.supply[5].bindings == 0);
	CHECK(create(6, {1, 2, 3, 4, 5}) == Status::limit);
	(void)S::end(2, 50);
	CHECK(bind(2, 2) == Status::revoked && create(6, {1, 2}) == Status::revoked);
	CHECK_MSG(g.supply[1].dependents == 0, "a supply that was refused is below its parent");
}
// A tree of three with a lease each, one whose holder lets go and one whose does not.
KTEST_CASE(supply, end)
{
	begin();
	CHECK(create(1, {}) == Status::ok && create(2, {1}) == Status::ok &&
	      create(3, {1}) == Status::ok);
	CHECK(bind(1, 1) == Status::ok && bind(2, 2) == Status::ok && bind(3, 3) == Status::ok);
	CHECK(keep(9, 5, 102));
	Stopped what{};
	uint64_t t = 0;
	CHECK(S::done(1, what, t) == Status::busy);
	CHECK(S::end(1, 50) == SupplyState::Live && S::end(1, 70) == SupplyState::Ending);
	work();
	CHECK(posted(1, SupplyEvent::Ending) && posted(2, SupplyEvent::Ending));
	CHECK(g.lease[2].state == LeaseIs::Quiescing && g.lease[2].asked_by == 50);
	CHECK_MSG(g.lease[1].state == LeaseIs::Held, "a lease was asked before what is below it ended");
	HostWorld::lease_sever(2);
	work();
	CHECK(g.supply[2].state == SupplyState::Clear && g.supply[1].state == SupplyState::Ending);
	CHECK(g.lease[3].state == LeaseIs::Quiescing);
	g.now = 50; // the deadline is the whole tree's
	work();
	CHECK(g.lease[3].state == LeaseIs::Clear && g.lease[1].state == LeaseIs::Clear);
	CHECK(g.supply[1].state == SupplyState::Clear && posted(1, SupplyEvent::Clear));
	CHECK(g.jobs.empty() && S::end(1, 90) == SupplyState::Clear);
	// What died before it is freed by its cut, and only by its own.
	CHECK(S::done(1, what, t) == Status::ok && freed(what, t) == 0);
	CHECK(S::done(2, what, t) == Status::ok && freed(what, t) == 5);
	CHECK(freed(what, t) == 0 && g.ledger.lost_pages == 0);
}
KTEST_CASE(supply, pinned)
{
	begin();
	CHECK(create(1, {}) == Status::ok && create(2, {1}) == Status::ok);
	g.lease[2].pinned = true;
	CHECK(bind(1, 1) == Status::ok && bind(2, 2) == Status::ok);
	(void)S::end(1, 50);
	work();
	HostWorld::lease_sever(1);
	work();
	CHECK(g.lease[2].state == LeaseIs::Held && posted(2, SupplyEvent::Pinned));
	CHECK_MSG(g.supply[1].state == SupplyState::Pinned, "a supply may be cut under a pinned one");
	Stopped what{};
	uint64_t t = 0;
	CHECK(S::done(1, what, t) == Status::invalid && S::done(2, what, t) == Status::invalid);
}

// A lease and a dependent that die while a supply lists them, and a supply without its provider.
KTEST_CASE(supply, forget)
{
	begin();
	CHECK(create(1, {}) == Status::ok && create(2, {1}) == Status::ok);
	CHECK(bind(1, 1) == Status::ok && bind(1, 2) == Status::ok && bind(1, 3) == Status::ok);
	const uint32_t link = S::forget(1, false, 2, false);
	CHECK_MSG(link != 0 && g.link[link].to == 2, "a Live supply keeps the link of what is gone");
	CHECK(S::forget(1, false, 2, false) == 0);
	(void)S::end(1, 50);
	CHECK_MSG(S::forget(1, false, 3, false) == 0, "a link was taken from under an end");
	CHECK(S::forget(1, true, 2, false) == 0);
	g.supply[2] = {}; // another's now
	g.lease[2] = g.lease[3] = {};
	work();
	CHECK(g.supply[2].state == SupplyState::Live && g.lease[1].state == LeaseIs::Quiescing);
	CHECK(g.lease[2].state == LeaseIs::Held && g.lease[3].state == LeaseIs::Held);
	S::abandon(1, 10);
	g.now = 10;
	work();
	CHECK_MSG(g.supply[1].state == SupplyState::Clear,
	          "an abandoned supply waits for its deadline");
	// A foreign processor does not stop with its lease.
	CHECK(create(4, {}) == Status::ok && bind(4, 4) == Status::ok);
	CHECK(S::forget(4, false, 4, true) != 0);
	S::abandon(4, 0);
	work();
	CHECK_MSG(g.supply[4].state == SupplyState::Pinned, "a foreign processor may lose its supply");
}
