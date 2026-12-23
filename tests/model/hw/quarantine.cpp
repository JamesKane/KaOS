// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-02.6 §8.2's H-1, spike S6 on lib/hwlife's quarantine: a driver dies while its device writes
// to a frame it was lent, and the frame's next owner must never see that.
//
// The device takes the writes to its one register in their order. A stop makes void what was
// programmed before it; programmed, it writes the frame once. The bus manager stops it, waits for
// its answer and has that proved. Whoever frees the frame gives it to its next owner, who writes to
// it too. The words are the stream's `decide`, the ledger and its one record, the lock over them,
// the frame and the register.
#include "kaos/hwlife/quarantine.hpp"

#include "../harness.hpp"
#include "kaos/check/checked_world.hpp"

#include <array>
#include <cstdio>
#include <initializer_list>

namespace {

namespace ck = kaos::check;
namespace hw = kaos::hwlife;
using ck::Model;
using ck::Result;
using kaos::model::Case;
using kaos::sync::Order;
using std::uint32_t;
using std::uint64_t;

constexpr uint64_t kDevice = 7, kDeviceWrote = 999, kNextOwner = 222;
enum Counter { kFreed, kDead, kAcked, kRequest, kEnding, kCounters };

struct alignas(8) Shared {
	uint64_t frame = 0, decide = 0, ctl = 0, graph = 0;
	hw::Ledger ledger;
	std::array<hw::QRecord, 1> records{};
};
Shared g;

template <class Base, hw::QuarantineFlaws F> struct World : Base {
	static constexpr hw::QuarantineFlaws quarantine_flaws = F;
	static void lock_graph() { Base::lock(&g.graph); }
	static void unlock_graph() { Base::unlock(&g.graph); }
};

enum class Driver { Dies, EndRaces };
enum class Bus { Never, After, Anytime, AnytimeAndAfter, TwoAfter };

template <class W> struct Quarantined {
	using Q = hw::Quarantine<W>;
	static constexpr hw::Stopped kStop{hw::Stopped::By::Device, kDevice};

	// A write to the device's register, and the word that there is one.
	static void program()
	{
		(void)W::fetch_add(&g.ctl, 1, Order::release);
		ck::kernel_add(kRequest);
	}
	static std::int64_t ask()
	{
		const uint64_t was = W::fetch_add(&g.ctl, uint64_t{1} << 32, Order::release);
		ck::kernel_add(kRequest);
		return std::int64_t(was >> 32);
	}
	static void teardown()
	{
		const bool ended = (W::load(&g.decide, Order::acquire) & hw::kDecideEnded) != 0;
		const bool died = Q::died(g.decide);
		ck::expect(!died || !ended, "the frames of a stream that its driver had ended are lost");
		if (died) {
			hw::QRecord r{};
			r.device_id = kDevice;
			r.pages = 1;
			ck::expect(Q::keep(g.ledger, r), "no record");
		} else {
			ck::kernel_add(kFreed);
		}
		ck::kernel_add(kDead);
	}
	static void stop(bool early)
	{
		const uint64_t t = Q::begin(g.ledger, kStop);
		const std::int64_t n = ask();
		if (!early) {
			ck::kernel_wait_above(kAcked, n);
		}
		uint32_t at = 0;
		hw::QRecord r{};
		while (Q::proved(g.ledger, kStop, t, at, r)) {
			ck::kernel_add(kFreed);
		}
	}
	static void after_death()
	{
		ck::kernel_wait_above(kDead, 0);
		stop(false);
	}
	static void device()
	{
		uint64_t acked = 0, programmed = 0;
		bool wrote = false;
		for (;;) {
			const uint64_t ctl = W::load(&g.ctl, Order::acquire), goes = ctl & 0xFFFF'FFFF,
			               stops = ctl >> 32;
			if (stops > acked) {
				acked++;
				programmed = goes;
				wrote = false;
				ck::kernel_add(kAcked);
			} else if (goes > programmed && !wrote) {
				W::store(&g.frame, kDeviceWrote, Order::relaxed);
				wrote = true;
			} else {
				ck::kernel_wait_above(kRequest, std::int64_t(goes + stops));
			}
		}
	}

	static Result run(const char* name, Driver driver, Bus bus, bool early = false)
	{
		Model m;
		m.name = name;
		m.regions = {{std::as_writable_bytes(std::span(&g, 1)), -1, false, "stream"}};
		m.counters = kCounters;
		m.reset = [] {
			g = {};
			g.ledger.records = g.records;
		};
		static constexpr std::size_t owner = 0, dev = 1;
		m.threads = {[] {
			             ck::kernel_wait_above(kFreed, 0);
			             W::store(&g.frame, kNextOwner, Order::relaxed);
		             },
		             device};
		if (driver == Driver::Dies) {
			m.threads.emplace_back([] {
				program();
				program(); // perhaps after a stop
				teardown();
			});
		} else {
			m.threads.emplace_back([] {
				program();
				ck::kernel_wait_above(kAcked, ask()); // it quiets its device
				ck::kernel_add(kEnding);
				Q::ended(g.decide);
			});
			m.threads.emplace_back([] { // its domain is killed while it is in that call
				ck::kernel_wait_above(kEnding, 0);
				teardown();
			});
		}
		if (bus == Bus::Anytime || bus == Bus::AnytimeAndAfter) {
			m.threads.emplace_back([early] { stop(early); });
		}
		if (bus != Bus::Never && bus != Bus::Anytime) {
			m.threads.emplace_back(after_death);
		}
		if (bus == Bus::TwoAfter) {
			m.threads.emplace_back(after_death);
		}
		m.final = [bus](std::span<const bool> done,
		                std::span<const std::int64_t> n) -> std::optional<std::string> {
			for (std::size_t i = 0; i < done.size(); i++) {
				if (!done[i] && i != owner && i != dev) {
					return "stranded";
				}
			}
			const uint64_t lost = ck::peek(&g.ledger.lost_pages);
			if (n[kFreed] > 1) {
				return "freed twice";
			}
			if (n[kFreed] == 1) {
				if (!done[owner] || ck::peek(&g.frame) != kNextOwner) {
					return "corruption: the device wrote to a frame that is another's";
				}
				return lost == 0
				           ? std::nullopt
						   : std::optional<std::string>("a frame that came back counts as lost");
			}
			if (lost != 1) {
				return "a frame in quarantine is not counted once";
			}
			return bus == Bus::Never || bus == Bus::Anytime
			           ? std::nullopt
					   : std::optional<std::string>("a stop after the death freed nothing");
		};
		return ck::check(m);
	}
};

using F = hw::QuarantineFlaws;
using Weak = Quarantined<World<ck::CheckedWorld, F{}>>;
using Sc = Quarantined<World<ck::SCWorld, F{}>>;
template <F flaws> using Flawed = Quarantined<World<ck::CheckedWorld, flaws>>;
using E = Case::Expect;

// The case table: if it cannot be built, the run cannot start either.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case kCases[] = {
    {"hw.quarantine", E::pass, [] { return Weak::run("hw.quarantine", Driver::Dies, Bus::After); },
	 nullptr, true},
    {"hw.quarantine.sc", E::pass,
	 [] { return Sc::run("hw.quarantine.sc", Driver::Dies, Bus::After); }, nullptr, true},
    {"hw.quarantine.never", E::pass,
	 [] { return Weak::run("hw.quarantine.never", Driver::Dies, Bus::Never); }, nullptr, true},
    {"hw.quarantine.anytime", E::pass,
	 [] { return Weak::run("hw.quarantine.anytime", Driver::Dies, Bus::Anytime); }, nullptr, true},
    {"hw.quarantine.early-and-after", E::pass,
	 [] { return Weak::run("hw.quarantine.early-and-after", Driver::Dies, Bus::AnytimeAndAfter); },
	 nullptr, true},
    {"hw.quarantine.two", E::pass,
	 [] { return Weak::run("hw.quarantine.two", Driver::Dies, Bus::TwoAfter); }, nullptr, true},
    {"hw.quarantine.end-races", E::pass,
	 [] { return Weak::run("hw.quarantine.end-races", Driver::EndRaces, Bus::After); }, nullptr,
	 true},
    {"hw.quarantine.end-races.sc", E::pass,
	 [] { return Sc::run("hw.quarantine.end-races.sc", Driver::EndRaces, Bus::After); }, nullptr,
	 true},
    {"hw.quarantine.flaw.free-at-death", E::flaw,
	 [] {
	     return Flawed<F{.free_at_death = true}>::run("free-at-death", Driver::Dies, Bus::Never);
     },
	 "corruption"},
    {"hw.quarantine.flaw.stale-stop", E::flaw,
	 [] { return Flawed<F{.stale_stop = true}>::run("stale-stop", Driver::Dies, Bus::Anytime); },
	 "corruption"},
    {"hw.quarantine.flaw.begun-ignored", E::flaw,
	 [] {
	     return Flawed<F{.begun_ignored = true}>::run("begun-ignored", Driver::Dies, Bus::Anytime);
     },
	 "corruption"},
    {"hw.quarantine.flaw.taken-twice", E::flaw,
	 [] { return Flawed<F{.taken_twice = true}>::run("taken-twice", Driver::Dies, Bus::TwoAfter); },
	 "freed twice"},
    {"hw.quarantine.flaw.unacknowledged", E::flaw,
	 [] { return Weak::run("unacknowledged", Driver::Dies, Bus::Anytime, true); }, "corruption"},
    {"hw.quarantine.flaw.end-ignored", E::flaw,
	 [] {
	     return Flawed<F{.end_ignored = true}>::run("end-ignored", Driver::EndRaces, Bus::After);
     },
	 "had ended are lost"},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, kCases);
	} catch (...) {
		std::fputs("quarantine: an exception ended the run\n", stderr);
		return 2;
	}
}
