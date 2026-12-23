// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `init.order`, `init.policy` and the way down (LLD-03.2 §4.2, §4.6, §4.8, §8), over fake services
// and a clock that the test moves.
#include "../../../system/servers/init/supervisor.hpp"

#include <functional>
#include <kaos/ktest/ktest.hpp>
#include <random>
#include <string>
#include <vector>

using namespace kaos::init;
using kaos::servicetable::Origin;

namespace {

struct Fake {
	struct Life {
		bool runs = false;
		uint64_t since = 0;
		bool stopping = false;
	};
	explicit Fake(const std::string& table) : text(table)
	{
		kaos::servicetable::Error e;
		ok = parse({text.data(), text.size()}, Origin::Boot, entries, count, e);
		sup.begin(entries, count, false);
	}
	Fake(const Fake&) = delete;
	Fake& operator=(const Fake&) = delete;

	// What Supervisor asks for.
	uint64_t now() const { return time; }
	bool start(uint32_t i)
	{
		for (uint32_t n = 0; n < count; n++) {
			if ((entries[i].needs >> n & 1) != 0 && sup.state(n) != State::Ready) {
				early = true;
			}
		}
		history.push_back({i, time});
		if (refuse) {
			return false;
		}
		life[i] = {.runs = true, .since = time, .stopping = false};
		return true;
	}
	void raise(uint32_t i, uint32_t bits)
	{
		if ((bits & KAOS_CONTROL_STOP) != 0) {
			for (uint32_t n = 0; n < count; n++) {
				if ((entries[n].needs >> i & 1) != 0 && life[n].runs) {
					wrong_stop = true;
				}
			}
			life[i].stopping = true;
			stops.push_back({i, time});
		}
		told[i] += (bits & KAOS_CONTROL_SERVICES) != 0 ? 1 : 0;
	}
	void kill(uint32_t i) { killed.push_back(i); }
	bool cleared() const { return clear_at <= time; }
	void note(uint32_t i, Note n, uint64_t) { notes.push_back({i, n}); }
	void over(Over how, uint32_t i)
	{
		ended = how;
		cause = i;
		is_over = true;
	}

	// The end of i's domain, as the supervisor's Wait_Set would tell it.
	void end(uint32_t i, int64_t code)
	{
		life[i].runs = false;
		sup.ended(i, code);
		sup.run();
	}
	void bury() // the kills that were ordered happen
	{
		while (!killed.empty()) {
			const uint32_t i = killed.back();
			killed.pop_back();
			end(i, -9);
		}
	}
	void ready(uint32_t i)
	{
		sup.ready(i);
		sup.run();
	}
	void go_to(uint64_t t)
	{
		time = t;
		sup.run();
		bury();
	}
	bool said(Note n) const
	{
		for (const auto& x : notes) {
			if (x.second == n) {
				return true;
			}
		}
		return false;
	}

	std::string text;
	Entry entries[kServicesMax];
	uint32_t count = 0;
	bool ok = false, early = false, wrong_stop = false, refuse = false, is_over = false;
	uint64_t time = 1000 * kSecond, clear_at = 0;
	Life life[kServicesMax];
	uint32_t told[kServicesMax]{};
	std::vector<std::pair<uint32_t, uint64_t>> history, stops;
	std::vector<uint32_t> killed;
	std::vector<std::pair<uint32_t, Note>> notes;
	Over ended = Over::PowerOff;
	uint32_t cause = 0;
	Supervisor<Fake> sup{*this};
};

std::string service(const std::string& name, const std::string& more = "")
{
	return "service " + name + "\n image " + name + "\n signature a/" + name + "\n" + more;
}

} // namespace

KTEST_CASE(init_order, random_tables)
{
	std::mt19937_64 random(kt_.seed + 1);
	for (uint32_t round = 0; round < 300; round++) {
		const auto n = uint32_t(1 + random() % 20);
		std::string text;
		for (uint32_t i = 0; i < n; i++) {
			std::string needs;
			for (uint32_t k = 0; k < i; k++) {
				needs += random() % 5 == 0 ? " s" + std::to_string(k) : "";
			}
			text += service("s" + std::to_string(i), needs.empty() ? "" : " needs" + needs + "\n");
		}
		Fake f(text);
		REQUIRE(f.ok);
		f.sup.run();
		// Those that need nothing start together, before any is ready.
		uint32_t free = 0;
		for (uint32_t i = 0; i < n; i++) {
			free += f.entries[i].needs == 0 ? 1 : 0;
		}
		CHECK(f.history.size() == free);
		for (uint32_t left = n; left != 0;) { // whoever runs gets ready, in any order
			std::vector<uint32_t> up;
			for (uint32_t i = 0; i < n; i++) {
				if (f.sup.state(i) == State::Up) {
					up.push_back(i);
				}
			}
			REQUIRE(!up.empty());
			f.ready(up[random() % up.size()]);
			left--;
		}
		CHECK(f.history.size() == n && !f.early);
		f.sup.shutdown(false);
		f.sup.run();
		for (uint32_t steps = 0; !f.is_over && steps < n; steps++) {
			std::vector<uint32_t> stopping;
			for (uint32_t i = 0; i < n; i++) {
				if (f.life[i].runs && f.life[i].stopping) {
					stopping.push_back(i);
				}
			}
			REQUIRE(!stopping.empty());
			f.end(stopping[random() % stopping.size()], 0);
		}
		CHECK(f.is_over && !f.wrong_stop && f.stops.size() == n);
	}
}

KTEST_CASE(init_policy, back_off)
{
	Fake f(service("a") + service("b", " needs a\n"));
	REQUIRE(f.ok);
	f.sup.run();
	f.ready(0);
	f.ready(1);
	const uint32_t want[] = {0, 1, 2, 4, 8, 16, 32, 60, 60};
	for (const uint32_t w : want) {
		const uint64_t before = f.time;
		const size_t starts = f.history.size();
		f.end(0, 1);
		if (w != 0) {
			CHECK(f.history.size() == starts);
			CHECK(f.sup.state(0) == State::Ended && f.sup.deadline() == before + w * kSecond);
			f.go_to(before + w * kSecond - 1);
			CHECK(f.history.size() == starts);
			f.go_to(before + w * kSecond);
		}
		CHECK(f.sup.state(0) == State::Up);
		f.ready(0);
	}
	// A minute of running, and it begins again.
	f.go_to(f.time + 60 * kSecond);
	const size_t starts = f.history.size();
	f.end(0, 1);
	CHECK(f.history.size() == starts + 1);
	// A restart does not stop the one that needs it: that one is told.
	CHECK(f.life[1].runs && f.told[1] >= 2);
	CHECK(f.sup.phase() == Phase::Running);
}

KTEST_CASE(init_policy, three_failures)
{
	Fake f(service("log", " grant log-ring\n") + service("c", " policy critical\n") +
	       service("n", " profile normal\n needs c\n"));
	REQUIRE(f.ok);
	f.sup.run();
	f.ready(0);
	f.ready(1);
	f.ready(2);
	// Three in more than a minute are not three.
	f.end(1, 1);
	f.ready(1);
	f.go_to(f.time + 31 * kSecond);
	f.end(1, 1);
	f.go_to(f.time + 31 * kSecond);
	f.ready(1);
	f.end(1, 1);
	CHECK(f.sup.phase() == Phase::Running);
	f.go_to(f.time + 4 * kSecond);
	f.ready(1);
	f.end(1, 1); // the third in 35 s
	CHECK(f.sup.phase() == Phase::ToSafe && f.said(Note::SafeProfile));
	CHECK(f.life[2].stopping && !f.life[0].stopping); // the log goes on
	f.clear_at = f.time + kSecond;
	f.end(2, 0);
	CHECK(f.sup.phase() == Phase::ToSafe); // the factory's domains are still there
	CHECK(f.sup.deadline() == f.time + kPollNs);
	f.go_to(f.clear_at);
	CHECK(f.sup.phase() == Phase::Running && f.sup.safe());
	CHECK(f.sup.state(1) == State::Up && f.sup.state(0) == State::Ready);
	f.ready(1);
	CHECK(!f.life[2].runs); // not of this profile
	for (uint32_t i = 0; i < 3; i++) {
		f.go_to(f.time + 2 * kSecond);
		f.end(1, 1);
	}
	CHECK(f.sup.phase() == Phase::Down && f.said(Note::Cannot));
	f.end(0, 0);
	CHECK(f.is_over && f.ended == Over::CannotStart && f.cause == 1);
}

KTEST_CASE(init_policy, never_ready)
{
	Fake f(service("c", " policy critical\n ready 100\n"));
	f.sup.run();
	CHECK(f.sup.deadline() == f.time + 100 * kSecond);
	uint32_t late = 0;
	while (!f.sup.safe() && late < 10) {
		f.notes.clear();
		f.go_to(f.sup.deadline());
		late += f.said(Note::Late) ? 1 : 0;
	}
	// More than a minute apart, but never ready: the safe profile, where it is tried again.
	CHECK(f.sup.safe() && late == 3 && f.sup.state(0) == State::Up);
}

KTEST_CASE(init_policy, once_and_refused)
{
	Fake f(service("o", " policy once\n endpoint none\n") + service("a", " needs o\n"));
	REQUIRE(f.ok);
	f.sup.run();
	CHECK(f.sup.state(1) == State::Waiting);
	f.end(0, 0);
	CHECK(f.sup.state(0) == State::Done && f.sup.state(1) == State::Up);
	f.go_to(f.time + 1000 * kSecond);
	CHECK(f.sup.starts(0) == 1);
	Fake g(service("a"));
	g.refuse = true;
	g.sup.run(); // at once, and then after its back-off
	CHECK(g.history.size() == 2 && g.sup.deadline() == g.time + kSecond);
	CHECK(g.said(Note::NotStarted));
}

KTEST_CASE(init_shutdown, hung)
{
	Fake f(service("vfs", " stop 20\n") + service("a", " needs vfs\n stop 5\n") +
	       service("b", " needs a\n stop 3600\n"));
	f.sup.run();
	f.ready(0);
	f.ready(1);
	f.ready(2);
	const uint64_t begin = f.time;
	f.sup.shutdown(true);
	f.sup.run();
	// b has no more than what is left when the vfs has its own.
	CHECK(f.sup.deadline() == begin + 70 * kSecond);
	f.go_to(begin + 70 * kSecond);
	CHECK(f.said(Note::StopLate) && f.life[1].stopping);
	f.go_to(begin + 70 * kSecond); // nothing was left for a
	CHECK(!f.life[1].runs && f.life[0].stopping);
	CHECK(f.sup.deadline() == begin + 90 * kSecond);
	f.sup.shutdown(false); // does not make it longer, or another
	f.go_to(begin + 90 * kSecond);
	CHECK(f.is_over && f.ended == Over::Reset && !f.wrong_stop);
}
