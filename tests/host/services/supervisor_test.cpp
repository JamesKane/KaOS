// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `init.order`, `init.policy` and the way down (LLD-03.2 §4.2, §4.6, §4.8, §8), over fake services
// and a clock that the test moves.
#include "../../../system/servers/init/extend.hpp"
#include "../../../system/servers/init/supervisor.hpp"

#include <algorithm>
#include <functional>
#include <kaos/ktest/ktest.hpp>
#include <memory>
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
		boot = count;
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
		if (entries[i].origin == Origin::Volume) {
			return true; // the test is the registrar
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
	bool give_up(uint32_t i) { return life[i].runs; }
	void forget_volume()
	{
		for (uint32_t i = boot; i < count; i++) {
			clear(i);
		}
	}
	void clear(uint32_t i)
	{
		entries[i] = {};
		entries[i].origin = Origin::Volume;
	}

	// Another table of the volume, as `init` does it. `texts` stay: entries look into them.
	bool begin_extend(const std::string& table)
	{
		texts.push_back(std::make_unique<std::string>(table));
		for (uint32_t i = 0; i < boot; i++) {
			next[i] = entries[i];
		}
		next_count = boot;
		kaos::servicetable::Error e;
		if (!parse({texts.back()->data(), texts.back()->size()}, Origin::Volume, next, next_count,
		           e)) {
			return false;
		}
		plan.plan(entries, boot, next, next_count);
		for (uint32_t i = boot; i < count; i++) {
			if (entries[i].name.size() != 0 && !plan.stays(entries, i, next)) {
				sup.retire(i);
			}
		}
		return true;
	}
	bool end_extend()
	{
		for (uint32_t i = boot; i < count; i++) {
			if (entries[i].name.size() != 0 && !plan.stays(entries, i, next) &&
			    sup.state(i) != State::Done) {
				return false;
			}
		}
		for (uint32_t i = boot; i < count; i++) {
			if (!plan.stays(entries, i, next)) {
				clear(i);
			}
		}
		count = boot;
		for (uint32_t j = boot; j < next_count; j++) {
			entries[plan.slot(j)] = next[j];
			count = std::max(count, plan.slot(j) + 1);
		}
		sup.extended(count);
		sup.run();
		return true;
	}
	uint32_t slot(const std::string& name) const
	{
		for (uint32_t i = 0; i < count; i++) {
			if (entries[i].name == name.c_str()) {
				return i;
			}
		}
		return kServicesMax;
	}
	void launch(uint32_t i) // what the registrar does with a start
	{
		if (i >= kServicesMax) {
			return; // the test has said so
		}
		sup.taken(i);
		life[i] = {.runs = true, .since = time, .stopping = false};
		sup.created(i);
		ready(i);
	}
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
	uint32_t count = 0, boot = 0, next_count = 0;
	Entry next[kServicesMax];
	Extension plan;
	std::vector<std::unique_ptr<std::string>> texts;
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

std::string of_volume(const std::string& name, const std::string& more = "")
{
	return "service " + name + "\n image /apps/" + name + "\n signature v/" + name + "\n" + more;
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

KTEST_CASE(init_volume, starts)
{
	Fake f(service("a"));
	f.sup.run();
	f.ready(0);
	REQUIRE(f.begin_extend(of_volume("v", " needs a\n ready 10\n")) && f.end_extend());
	const uint32_t v = f.slot("v");
	REQUIRE(v == 1);
	// Until the registrar takes it, its time does not run.
	CHECK(f.sup.state(v) == State::Starting && f.sup.starts(v) == 1);
	CHECK(f.sup.deadline() == kNever);
	f.go_to(f.time + 1000 * kSecond);
	CHECK(f.sup.starts(v) == 1);
	f.sup.taken(v);
	CHECK(f.sup.deadline() == f.time + 10 * kSecond);
	f.go_to(f.time + 10 * kSecond); // it took it, and did nothing
	CHECK(f.said(Note::Late) && f.said(Note::NotStarted) && f.sup.starts(v) == 2);
	f.sup.start_failed(v);
	f.sup.run();
	CHECK(f.sup.state(v) == State::Ended && !f.sup.plain(v));
	f.go_to(f.sup.deadline());
	f.sup.start_failed(v); // the third in a minute
	CHECK(f.sup.plain(v) && f.sup.phase() == Phase::Running);
	f.go_to(f.sup.deadline());
	f.launch(v);
	CHECK(f.sup.state(v) == State::Ready && f.sup.starts(v) == 4);
	// Created and never ready: its domain is killed.
	f.end(v, 1);
	f.go_to(f.sup.deadline());
	f.sup.taken(v);
	f.life[v].runs = true;
	f.sup.created(v);
	f.go_to(f.sup.deadline());
	CHECK(!f.life[v].runs && f.sup.state(v) == State::Ended);
}

KTEST_CASE(init_volume, another_table)
{
	Fake f(service("a"));
	f.sup.run();
	f.ready(0);
	REQUIRE(f.begin_extend(of_volume("x") + of_volume("y", " needs x\n") + of_volume("z")));
	REQUIRE(f.end_extend());
	const uint32_t x = f.slot("x"), y = f.slot("y"), z = f.slot("z");
	REQUIRE(x < kServicesMax && y < kServicesMax && z < kServicesMax);
	f.launch(x);
	f.launch(y);
	f.launch(z);
	const uint32_t y_starts = f.sup.starts(y);
	// z goes on in its slot though it is the first now; x changes, y goes, w is new.
	REQUIRE(f.begin_extend(of_volume("z") + of_volume("w", " needs x\n") +
	                       of_volume("x", " stop 7\n")));
	CHECK(f.life[x].stopping && f.life[y].stopping && !f.life[z].stopping);
	CHECK(!f.end_extend());
	f.end(x, 0);
	CHECK(!f.end_extend());
	f.go_to(f.sup.deadline()); // y does not stop
	CHECK(!f.life[y].runs && f.said(Note::StopLate));
	const size_t before = f.history.size();
	REQUIRE(f.end_extend());
	CHECK(f.slot("z") == z && f.slot("x") == x && f.slot("y") == kServicesMax);
	const uint32_t w = f.slot("w");
	REQUIRE(w < kServicesMax);
	CHECK(f.life[z].runs && f.sup.state(z) == State::Ready && f.sup.starts(z) == 1);
	CHECK(f.history.size() == before + 1 && f.history.back().first == x);
	CHECK(f.sup.starts(x) == 2 && f.sup.state(w) == State::Waiting);
	f.launch(x);
	CHECK(f.sup.state(w) == State::Starting && f.entries[w].needs == uint64_t{1} << x);
	CHECK(w != y || f.sup.starts(w) == y_starts + 1); // no attempt has another's number
	// None at all, while one is asked for that nobody has taken.
	REQUIRE(f.begin_extend(""));
	f.end(x, 0);
	f.end(z, 0);
	REQUIRE(f.end_extend());
	CHECK(f.count == 1 && f.sup.state(0) == State::Ready && f.life[0].runs);
	f.sup.shutdown(false);
	f.sup.run();
	f.end(0, 0);
	CHECK(f.is_over);
}

KTEST_CASE(init_volume, tables_at_random)
{
	std::mt19937_64 random(kt_.seed + 2);
	Fake f(service("a"));
	f.sup.run();
	f.ready(0);
	for (uint32_t round = 0; round < 300; round++) {
		std::vector<std::string> names;
		for (uint32_t i = 0; i < 12; i++) {
			if (random() % 2 != 0) {
				names.push_back("s" + std::to_string(i));
			}
		}
		std::shuffle(names.begin(), names.end(), random);
		std::string table;
		for (size_t i = 0; i < names.size(); i++) {
			const std::string need =
			    i != 0 && random() % 3 == 0 ? " needs " + names[random() % i] + "\n" : "";
			table += of_volume(names[i], need + " stop " + std::to_string(1 + random() % 2) + "\n");
		}
		REQUIRE(f.begin_extend(table));
		f.sup.run();
		for (uint32_t i = 1; i < f.count; i++) {
			if (f.life[i].runs && f.life[i].stopping) {
				f.end(i, 0);
			}
		}
		REQUIRE(f.end_extend());
		for (uint32_t steps = 0; steps < 12; steps++) {
			for (uint32_t i = 1; i < f.count; i++) {
				if (f.sup.state(i) == State::Starting) {
					f.launch(i);
				}
			}
		}
		for (const std::string& name : names) {
			const uint32_t i = f.slot(name);
			REQUIRE(i < f.count);
			CHECK_MSG(f.sup.state(i) == State::Ready && f.life[i].runs, name.c_str());
		}
		for (uint32_t i = 1; i < f.count; i++) {
			CHECK(f.entries[i].name.size() != 0 || !f.life[i].runs);
		}
	}
	CHECK(!f.early);
}
