// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-02.6 §8.2's H-2, spike S8 on lib/hwlife's supplies, with its quarantine: providers end their
// supplies and cut them while a driver uses a device behind them.
//
// THE BUS ERROR: a load through a translation that a core still has, to a device one of whose
// supplies is cut. A page fault is what a driver may get. A lease is severed in steps, as the
// kernel's is: its mapping goes, then every core's translation, then it is Clear. Its state never
// goes back.
//
// Steps are the size of a lock (the graph's, or a lease's): what is in between is plain memory,
// which the checker folds into its states. Weak order is not the question here.
//
// Supplies 1 to 3; lease 1 is the device's, with a window and perhaps a stream; lease 2 a foreign
// processor's, which cannot be ended. Each provider runs the jobs of the ends it began, as a core's
// reclaim thread does.
#include "kaos/hwlife/supply.hpp"

#include "../harness.hpp"
#include "kaos/check/checked_world.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <type_traits>
#include <vector>

namespace {

namespace ck = kaos::check;
namespace hw = kaos::hwlife;
using ck::Model;
using ck::Result;
using hw::Idx;
using hw::Status;
using hw::SupplyState;
using kaos::model::Case;
using std::size_t;
using std::uint32_t;
using std::uint64_t;
using std::uint8_t;

constexpr Idx kWindow = 1, kForeign = 2;
constexpr uint32_t kSupplies = 4, kLeases = 3, kLinks = 9; // each with a slot 0 that is none
constexpr uint64_t kDeadline = 50;
enum Counter { kChange, kTold, kFinished, kCounters };

enum class LeaseIs : uint8_t { Held, Quiescing, Severing, Clear };

struct Lease {
	std::array<uint64_t, hw::kLeaseSupplies> supply;
	uint64_t decide; // its stream's
	LeaseIs state;
	bool pinned, exists;
	bool mapped, translated; // its window, and in a core's TLB
	bool lent;               // a frame, to its device
	std::array<uint8_t, 2> reserved;
};
struct Jobs {
	std::array<Idx, 3> of;
	uint32_t n;
};
// All that is shared. No padding: the checker compares its bytes.
struct Machine {
	std::array<hw::SupplyBody, kSupplies> supply;
	std::array<hw::SupplyLink, kLinks> link;
	std::array<Lease, kLeases> lease;
	std::array<Jobs, ck::kMaxThreads> jobs;
	std::array<hw::QRecord, 1> records;
	uint64_t stop_seq, lost_pages; // the ledger's, for the checker
	uint64_t now;
	std::array<bool, kSupplies> cut;
	std::array<uint8_t, kSupplies> bound_at_end, dependents_at_end; // how many it had
	uint32_t links;
	uint32_t freed; // times the lent frame came back
	uint32_t gone;  // the driver found no window, and has left
};
static_assert(sizeof(Machine) % 8 == 0 && std::has_unique_object_representations_v<Lease> &&
              std::has_unique_object_representations_v<hw::SupplyBody>);
Machine g;
hw::Ledger g_ledger;
bool g_locked;     // G is held: until it is let go, one step
bool g_invariants; // off, for a control: the bus error must be seen by itself
bool g_streams;    // the lease has one

// What feeds what, in the hardware: a supply's parents, by the machine.
std::array<std::vector<Idx>, kSupplies> g_parents;
std::vector<Idx> g_needs; // the window's

const char* const kNames[] = {"-", "S1", "S2", "S3"};
std::string says(Idx s, const char* what)
{
	return std::string(kNames[s]) + what;
}

uint8_t count(Idx head)
{
	uint8_t n = 0;
	for (Idx i = head; i != 0; i = g.link[i].next) {
		n++;
	}
	return n;
}
void invariants()
{
	for (Idx s = 1; s < kSupplies; s++) {
		const hw::SupplyBody& x = g.supply[s];
		if (x.state == SupplyState::Live) {
			continue;
		}
		ck::expect(count(x.bindings) == g.bound_at_end[s], says(s, " took a binding as it ended"));
		ck::expect(count(x.dependents) == g.dependents_at_end[s],
		           says(s, " took a dependent as it ended"));
		if (x.state < SupplyState::Clear) {
			continue;
		}
		for (Idx i = x.bindings; i != 0; i = g.link[i].next) {
			const Lease& l = g.lease[g.link[i].to];
			ck::expect(l.pinned || (l.state == LeaseIs::Clear && !l.mapped && !l.translated),
			           says(s, " is over, and a lease of its is not Clear"));
			ck::expect(!l.pinned || x.state == SupplyState::Pinned, says(s, " is not Pinned"));
		}
		for (Idx i = x.dependents; i != 0; i = g.link[i].next) {
			const SupplyState st = g.supply[g.link[i].to].state;
			ck::expect(st >= SupplyState::Clear, says(s, " is over, and a dependent is not"));
			ck::expect(st != SupplyState::Pinned || x.state == SupplyState::Pinned,
			           says(s, " may be cut under a Pinned dependent"));
		}
	}
}
void gate(const char* what)
{
	if (g_locked) {
		return;
	}
	ck::step(what);
	if (g_invariants) {
		invariants();
	}
}
template <class T> T seen(T v)
{
	ck::observe(uint64_t(v));
	return v;
}

template <hw::SupplyFlaws F> struct World : ck::CheckedWorld {
	static constexpr hw::SupplyFlaws supply_flaws = F;

	static void lock_graph()
	{
		gate("graph");
		g_locked = true;
		for (const hw::SupplyBody& x : g.supply) { // what is decided under it depends on these
			ck::observe(uint64_t(x.state));
		}
	}
	static void unlock_graph()
	{
		for (Idx s = 1; s < kSupplies; s++) {
			if (g.supply[s].state == SupplyState::Live) {
				g.bound_at_end[s] = count(g.supply[s].bindings);
				g.dependents_at_end[s] = count(g.supply[s].dependents);
			}
		}
		g.stop_seq = g_ledger.stop_seq;
		g.lost_pages = g_ledger.lost_pages;
		g_locked = false;
	}
	static hw::SupplyBody& supply(Idx i) { return g.supply[i]; }
	static hw::SupplyLink& supply_link(Idx i) { return g.link[i]; }
	static hw::Ledger& ledger() { return g_ledger; }

	static bool lease_pinned(Idx i) { return g.lease[i].pinned; }
	static bool lease_held(Idx i)
	{
		gate("held?");
		return seen(g.lease[i].state == LeaseIs::Held);
	}
	static bool lease_severing(Idx i) { return seen(g.lease[i].state >= LeaseIs::Severing); }
	static bool lease_clear(Idx i)
	{
		gate("clear?");
		return seen(g.lease[i].state == LeaseIs::Clear);
	}
	static bool hold_supply(Idx i) { return i != 0; }
	static bool hold_lease(Idx i) { return i != 0; } // none dies here
	static bool lease_add_supply(Idx i, uint64_t koid, Idx)
	{
		for (uint64_t& s : g.lease[i].supply) {
			if (s == 0) {
				s = koid;
				return true;
			}
		}
		return false;
	}
	static void lease_ask(Idx i, uint64_t)
	{
		gate("ask");
		if (seen(g.lease[i].state) == LeaseIs::Held) {
			g.lease[i].state = LeaseIs::Quiescing;
			ck::kernel_add(kTold);
		}
	}
	// Whoever begins it does it all.
	static void lease_sever(Idx i, bool by_holder = false)
	{
		Lease& l = g.lease[i];
		gate("sever");
		if (seen(l.state) >= LeaseIs::Severing) {
			return;
		}
		l.state = LeaseIs::Severing;
		gate("unmap");
		l.mapped = false;
		gate("shoot down");
		l.translated = false;
		if (g_streams) {
			using Q = hw::Quarantine<World>;
			if (by_holder) {
				gate("end stream");
				Q::ended(l.decide);
			}
			gate("stream's end");
			if (Q::died(l.decide)) {
				hw::QRecord r{};
				r.supply_koid[0] = l.supply[0];
				r.pages = 1;
				ck::expect(Q::keep(g_ledger, r), "no record");
			} else {
				g.freed++;
			}
			l.lent = false;
		}
		gate("clear");
		l.state = LeaseIs::Clear;
		changed();
	}
	static void supply_work(Idx s)
	{
		Jobs& mine = g.jobs[size_t(ck::current_thread())];
		mine.of[mine.n++] = s;
	}
	static void supply_post(Idx, hw::SupplyEvent e)
	{
		ck::kernel_add(kTold);
		if (e != hw::SupplyEvent::Ending) {
			ck::kernel_add(kFinished);
		}
	}
	static uint64_t change_token() { return uint64_t(ck::kernel_load(kChange)); }
	static void changed() { ck::kernel_add(kChange); }
	static uint64_t now_ns()
	{
		gate("now");
		return seen(g.now);
	}
};

// ---- Who takes part ----------------------------------------------------------------------------

bool powered(Idx s)
{
	return !g.cut[s] && std::ranges::all_of(g_parents[s], powered);
}
bool window_powered()
{
	return std::ranges::all_of(g_needs, powered);
}
void map()
{
	gate("map");
	Lease& l = g.lease[kWindow];
	if (!seen(l.exists) || seen(l.state) >= LeaseIs::Severing) {
		return;
	}
	for (Idx s = 1; s < kSupplies; s++) {
		for (Idx i = g.supply[s].bindings; i != 0; i = g.link[i].next) {
			ck::expect(g.link[i].to != kWindow || g.supply[s].state < SupplyState::Clear,
			           says(s, " is over, and the window is mapped"));
		}
	}
	l.mapped = l.translated = true;
}
void load()
{
	gate("load");
	if (seen(g.lease[kWindow].translated)) {
		ck::expect(window_powered(), "BUS ERROR: a load from a device whose supply is cut");
	}
}
void await(Counter c)
{
	ck::kernel_wait_above(c, 0);
}
void cut(Idx s)
{
	gate("cut");
	for (Idx i = g.supply[s].bindings; i != 0; i = g.link[i].next) {
		ck::expect(!g.lease[g.link[i].to].pinned, "a foreign processor lost its supply");
	}
	g.cut[s] = true;
}

template <hw::SupplyFlaws F> struct Scene {
	using W = World<F>;
	using S = hw::Supplies<W>;
	using Q = hw::Quarantine<W>;

	static void work()
	{
		Jobs& mine = g.jobs[size_t(ck::current_thread())];
		while (mine.n != 0) {
			uint64_t token = ~uint64_t{0};
			bool moved = false;
			for (uint32_t i = 0; i < mine.n;) {
				hw::Until until;
				const hw::Went w = seen(S::step(mine.of[i], until));
				moved = moved || w != hw::Went::Waits;
				if (w == hw::Went::Over) {
					mine.of[i] = mine.of[--mine.n];
					mine.of[mine.n] = 0;
					continue;
				}
				token = w == hw::Went::Waits ? std::min(token, until.token) : token;
				i++;
			}
			if (!moved) {
				ck::kernel_wait_above(kChange, std::int64_t(token));
			}
		}
	}
	// A provider's: its supply ends, it hears how, and it cuts what is Clear.
	static SupplyState end(Idx s)
	{
		(void)seen(S::end(s, kDeadline));
		work();
		for (;;) {
			const std::int64_t token = ck::kernel_load(kChange);
			gate("over?");
			if (const SupplyState st = seen(g.supply[s].state); st >= SupplyState::Clear) {
				return st;
			}
			ck::kernel_wait_above(kChange, token);
		}
	}
	static void end_and_cut(Idx s)
	{
		if (end(s) == SupplyState::Clear) {
			cut(s);
		}
	}
	static bool bind(Idx s, Idx lease)
	{
		bool linked = false;
		return seen(S::bind(s, lease, ++g.links, linked)) == Status::ok;
	}
	static bool create(Idx s, std::initializer_list<Idx> parents)
	{
		std::array<Idx, 2> links{};
		for (size_t i = 0; i < parents.size(); i++) {
			links[i] = ++g.links;
		}
		return seen(S::create(s, 100 + s, std::span(parents.begin(), parents.size()),
		                      std::span(links.data(), parents.size()))) == Status::ok;
	}
	// The window's lease is minted bound: nobody has it before.
	static void mint(Idx s)
	{
		if (bind(s, kWindow)) {
			gate("mint");
			g.lease[kWindow].exists = true;
			if (seen(g.gone) != 0) {
				W::lease_sever(kWindow, true);
			}
		}
	}
	// The driver, who lets go when it is told that something ends, or only when it is over.
	static void driver()
	{
		map();
		load();
		await(kTold);
		load();
		if (seen(g.lease[kWindow].exists)) {
			W::lease_sever(kWindow, true);
		} else {
			g.gone = 1;
		}
		load();
	}
	static void stubborn()
	{
		map();
		load();
		await(kFinished);
		load();
	}
	static void time_passes()
	{
		gate("time");
		g.now = 2 * kDeadline;
		ck::kernel_add(kChange); // the end's timer
	}

	struct Plan {
		const char* name = nullptr;
		std::vector<std::function<void()>> threads;
		std::vector<Idx> over;                       // by the end
		std::vector<std::pair<Idx, Idx>> bound = {}; // when it begins, supply and lease
		std::vector<Idx> needs = {};
		std::array<std::vector<Idx>, kSupplies> parents = {};
		bool invariants = true;
		bool streams = false;
	};
	static Result run(Plan p)
	{
		g_invariants = p.invariants;
		g_streams = p.streams;
		g_needs = p.needs;
		g_parents = p.parents;
		Model m;
		m.name = p.name;
		m.counters = kCounters;
		m.folded = {std::as_bytes(std::span(&g, 1))};
		m.threads = p.threads;
		m.reset = [&p] {
			g = {};
			g_locked = false;
			g_ledger = {.records = g.records, .stop_seq = 0, .lost_pages = 0};
			for (Idx s = 1; s < kSupplies; s++) {
				g.supply[s].koid = 100 + s;
			}
			g.lease[kForeign].pinned = g.lease[kForeign].exists = true;
			g.lease[kWindow].lent = p.streams;
			for (const auto& [s, l] : p.bound) {
				(void)bind(s, l);
				g.lease[l].exists = true;
			}
		};
		m.final = [&p](std::span<const bool> done,
		               std::span<const std::int64_t>) -> std::optional<std::string> {
			if (!std::ranges::all_of(done, [](bool d) { return d; })) {
				return "stranded: an end that is never over";
			}
			for (const Idx s : p.over) {
				if (g.supply[s].state < SupplyState::Clear) {
					return says(s, " never ended");
				}
			}
			if (g.lease[kWindow].translated && g.lease[kWindow].state == LeaseIs::Clear) {
				return "a translation outlived its lease";
			}
			if (p.streams && (g.freed != 1 || g_ledger.lost_pages != 0)) {
				return "a frame is lost after DONE";
			}
			return std::nullopt;
		};
		return ck::check(m);
	}

	// ---- S8's machines -------------------------------------------------------------------------

	// M1: a window behind two supplies, both ended at once.
	static Result two_enders(const char* name)
	{
		return run({.name = name,
		            .threads = {[] { end_and_cut(1); }, [] { end_and_cut(2); }, driver},
		            .over = {1, 2},
		            .bound = {{1, kWindow}, {2, kWindow}},
		            .needs = {1, 2}});
	}
	// M1b: and a driver that does not let go.
	static Result deadline(const char* name, bool invariants = true)
	{
		return run(
		    {.name = name,
			 .threads = {[] { end_and_cut(1); }, [] { end_and_cut(2); }, stubborn, time_passes},
			 .over = {1, 2},
			 .bound = {{1, kWindow}, {2, kWindow}},
			 .needs = {1, 2},
			 .invariants = invariants});
	}
	// M1c: the second provider binds it late, as the first one's end severs it.
	static Result late_bind(const char* name)
	{
		return run({.name = name,
		            .threads = {[] { end_and_cut(1); },
		                        [] {
			                        (void)bind(2, kWindow);
			                        end_and_cut(2);
		                        },
		                        driver},
		            .over = {1, 2},
		            .bound = {{1, kWindow}},
		            .needs = {1, 2}});
	}
	// M2: a supply is made below one that ends.
	static Result dependent(const char* name, bool invariants = true)
	{
		return run({.name = name,
		            .threads = {[] {
			                        if (create(2, {1})) {
				                        mint(2);
				                        end_and_cut(2);
			                        }
		                        },
		                        [] { end_and_cut(1); }, driver},
		            .over = {1},
		            .needs = {2},
		            .parents = {{{}, {}, {1}, {}}},
		            .invariants = invariants});
	}
	// M3: one below two that end.
	static Result diamond(const char* name, bool invariants = true)
	{
		return run({.name = name,
		            .threads = {[] {
			                        if (create(3, {1, 2})) {
				                        mint(3);
			                        }
		                        },
		                        [] { end_and_cut(1); }, [] { end_and_cut(2); }, driver},
		            .over = {1, 2},
		            .needs = {3},
		            .parents = {{{}, {}, {}, {1, 2}}},
		            .invariants = invariants});
	}
	// M4: with a foreign processor on it. `blind`: a provider that does not look how it ended.
	static Result pinned(const char* name, bool blind)
	{
		return run({.name = name,
		            .threads = {[blind] {
			                        if (!blind) {
				                        end_and_cut(1);
				                        hw::Stopped what{};
				                        uint64_t t = 0;
				                        ck::expect(S::done(1, what, t) == Status::invalid,
										           "DONE of a Pinned supply");
				                        return;
			                        }
			                        (void)end(1);
			                        cut(1);
		                        },
		                        driver},
		            .over = {1},
		            .bound = {{1, kForeign}, {1, kWindow}},
		            .needs = {1}});
	}
	// M5: something is bound to a supply as it ends.
	static Result bind_races(const char* name)
	{
		return run({.name = name,
		            .threads = {[] { end_and_cut(1); }, [] { (void)bind(1, kForeign); }, driver},
		            .over = {1},
		            .bound = {{1, kWindow}},
		            .needs = {1}});
	}

	// ---- Not S8's: the cut as the proof of a stop ----------------------------------------------

	// The driver dies at some time, or is still there at the deadline. Its device goes on writing
	// to the frame it was lent until it is cut. Then DONE, and the frame is free.
	static Result cut_proves(const char* name, bool dies)
	{
		std::vector<std::function<void()>> threads = {
		    [] {
			    end_and_cut(1);
			    hw::Stopped what{};
			    uint64_t t = 0;
			    ck::expect(S::done(1, what, t) == Status::ok, "DONE is refused");
			    uint32_t at = 0;
			    hw::QRecord r{};
			    while (Q::proved(g_ledger, what, t, at, r)) {
				    g.freed++;
			    }
		    },
		    [] {
			    for (uint32_t i = 0; i < 2; i++) {
				    gate("the device writes");
				    ck::expect(!seen(powered(1)) || seen(g.freed) == 0,
					           "corruption: the device wrote to a frame that is another's");
			    }
		    },
		    time_passes};
		if (dies) {
			threads.emplace_back([] { W::lease_sever(kWindow); });
		}
		return run({.name = name,
		            .threads = threads,
		            .over = {1},
		            .bound = {{1, kWindow}},
		            .needs = {1},
		            .streams = true});
	}
};

using F = hw::SupplyFlaws;
using Sound = Scene<F{}>;
template <F flaws> using Flawed = Scene<flaws>;
using E = Case::Expect;

// The case table: if it cannot be built, the run cannot start either.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case kCases[] = {
    {"hw.supply.two-enders", E::pass, [] { return Sound::two_enders("two-enders"); }, nullptr,
	 true},
    {"hw.supply.deadline", E::pass, [] { return Sound::deadline("deadline"); }, nullptr, true},
    {"hw.supply.late-bind", E::pass, [] { return Sound::late_bind("late-bind"); }, nullptr, true},
    {"hw.supply.dependent", E::pass, [] { return Sound::dependent("dependent"); }, nullptr, true},
    {"hw.supply.diamond", E::pass, [] { return Sound::diamond("diamond"); }, nullptr, true},
    {"hw.supply.pinned", E::pass, [] { return Sound::pinned("pinned", false); }, nullptr, true},
    {"hw.supply.bind-races", E::pass, [] { return Sound::bind_races("bind-races"); }, nullptr,
	 true},
    {"hw.supply.cut-proves", E::pass, [] { return Sound::cut_proves("cut-proves", false); },
	 nullptr, true},
    {"hw.supply.cut-proves.dies", E::pass,
	 [] { return Sound::cut_proves("cut-proves.dies", true); }, nullptr, true},
    {"hw.supply.flaw.take-unwaited", E::flaw,
	 [] { return Flawed<F{.take_unwaited = true}>::two_enders("take-unwaited"); }, "is not Clear"},
    {"hw.supply.flaw.take-unwaited.bus", E::flaw,
	 [] { return Flawed<F{.take_unwaited = true}>::deadline("take-unwaited.bus", false); },
	 "BUS ERROR"},
    {"hw.supply.flaw.over-before-take", E::flaw,
	 [] { return Flawed<F{.over_before_take = true}>::two_enders("over-before-take"); },
	 "is not Clear"},
    {"hw.supply.flaw.dependents-skipped", E::flaw,
	 [] { return Flawed<F{.dependents_skipped = true}>::dependent("dependents-skipped"); },
	 "a dependent is not"},
    {"hw.supply.flaw.dependents-skipped.bus", E::flaw,
	 [] {
	     return Flawed<F{.dependents_skipped = true}>::dependent("dependents-skipped.bus", false);
     },
	 "BUS ERROR"},
    {"hw.supply.flaw.binds-ending", E::flaw,
	 [] { return Flawed<F{.binds_ending = true}>::bind_races("binds-ending"); }, "took a binding"},
    {"hw.supply.flaw.cut-pinned", E::flaw, [] { return Sound::pinned("cut-pinned", true); },
	 "a foreign processor"},
    {"hw.supply.flaw.dependent-unwaited", E::flaw,
	 [] { return Flawed<F{.dependent_unwaited = true}>::diamond("dependent-unwaited"); },
	 "a dependent is not"},
    {"hw.supply.flaw.dependent-unwaited.bus", E::flaw,
	 [] { return Flawed<F{.dependent_unwaited = true}>::diamond("dependent-unwaited.bus", false); },
	 "BUS ERROR"},
    {"hw.supply.flaw.severed-refused", E::flaw,
	 [] { return Flawed<F{.severed_refused = true}>::late_bind("severed-refused"); }, "BUS ERROR"},
    {"hw.supply.flaw.token-late", E::flaw,
	 [] { return Flawed<F{.token_late = true}>::two_enders("token-late"); }, "stranded"},
    {"hw.supply.flaw.stop-at-end", E::flaw,
	 [] { return Flawed<F{.stop_at_end = true}>::cut_proves("stop-at-end", false); },
	 "lost after DONE"},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, kCases);
	} catch (...) {
		std::fputs("supply: an exception ended the run\n", stderr);
		return 2;
	}
}
