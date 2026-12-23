// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The provider's server and the clients of a node (LLD-05.8 §8, LLD-05.1 §8), without a system.
#include <kaos/devices/block.h>
#include <kaos/driver/clients.hpp>
#include <kaos/driver/provider_server.hpp>
#include <kaos/ktest/ktest.hpp>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace kaos::driver;

namespace {

struct Fake final : ProviderDevice {
	std::map<uint64_t, bool> state;
	std::string record;
	uint32_t fail_at = ~0U, steps = 0, writes = 0;

	static uint64_t key(const Item& i) { return uint64_t{i.kind} << 32 | i.cells[0]; }
	Status check(const Item& i) override
	{
		return i.cells[0] == 99 ? Status::NotFound : Status::Ok;
	}
	Status on(const Item& i) override
	{
		if (steps++ == fail_at) {
			return Status::IoError;
		}
		writes++;
		record += "?RDPCrGF"[i.kind];
		state[key(i)] = true;
		return Status::Ok;
	}
	Status off(const Item& i) override
	{
		writes++;
		state[key(i)] = false;
		return Status::Ok;
	}
	bool is_on(const Item& i) override { return state[key(i)]; }
	bool same(const Item& a, const Item& b) override { return a.cells[0] == b.cells[0]; }
	Expected<uint64_t> rate(const Item&, uint64_t, uint64_t highest, bool only) override
	{
		return {only ? Status::Ok : Status::Busy, highest};
	}
	void settle() override { record += '.'; }
};
struct Bench {
	Fake device;
	std::unique_ptr<ProviderServer> server = std::make_unique<ProviderServer>(device);
	uint64_t words[32]{};

	Answer say(bool manager, uint64_t serial, uint64_t tag, const std::vector<uint64_t>& w)
	{
		std::copy(w.begin(), w.end(), words);
		Request r{.tag = tag, .words = words, .count = uint32_t(w.size()), .cap = 0};
		return server->serve(manager, serial, r);
	}
	Answer feed(uint64_t serial, const std::vector<Item>& items, uint64_t flags = 0)
	{
		std::vector<uint64_t> w = {serial, flags};
		for (const Item& i : items) {
			w.push_back(i.cells[0] | uint64_t{i.kind} << 32 | uint64_t{i.count} << 48);
			w.push_back(i.cells[1] | uint64_t{i.cells[2]} << 32);
		}
		return say(true, 0, KAOS_PROVIDER_FEED, w);
	}
	Status turn(uint64_t serial, uint64_t item, bool on)
	{
		return say(false, serial, KAOS_PROVIDER_SWITCH, {item, on ? 1U : 0U}).status;
	}
};
Item clock_of(uint32_t n)
{
	return {.kind = KAOS_INPUT_CLOCK, .count = 1, .cells = {n}};
}

} // namespace

KTEST_CASE(provider, users)
{
	for (uint32_t seed = 0; seed < 50; seed++) {
		std::mt19937 rng(seed);
		Bench b;
		constexpr uint32_t kFeeds = 6, kClocks = 5;
		std::vector<Item> items[kFeeds];
		std::vector<bool> on[kFeeds];
		bool wrong = false;
		for (uint32_t step = 0; step < 400; step++) {
			const uint32_t f = rng() % kFeeds;
			if (items[f].empty()) {
				for (uint32_t c = 0; c < kClocks; c++) {
					if (rng() % 2 == 0) {
						items[f].push_back(clock_of(c));
					}
				}
				items[f].push_back(clock_of(kClocks)); // all have this one
			}
			if (on[f].empty() || rng() % 8 == 0) {
				CHECK(b.feed(f + 1, items[f]).status == Status::Ok); // the driver started again
				on[f].assign(items[f].size(), true);
			} else {
				const uint32_t i = uint32_t(rng() % items[f].size());
				on[f][i] = rng() % 2 == 0;
				CHECK(b.turn(f + 1, i, on[f][i]) == Status::Ok);
			}
			for (uint32_t c = 0; c <= kClocks; c++) {
				bool want = false;
				for (uint32_t k = 0; k < kFeeds; k++) {
					for (size_t i = 0; i < on[k].size(); i++) {
						want = want || (on[k][i] && items[k][i].cells[0] == c);
					}
				}
				wrong = wrong || b.device.state[Fake::key(clock_of(c))] != want;
			}
		}
		CHECK(!wrong);
	}
}

KTEST_CASE(provider, order)
{
	Bench b;
	const std::vector<Item> all = {
	    {.kind = KAOS_INPUT_RESET, .count = 1, .cells = {1}},
	    clock_of(1),
	    {.kind = KAOS_INPUT_PINS, .count = 2, .cells = {2, 0}}, // another state
	    {.kind = KAOS_INPUT_PINS, .count = 2, .cells = {1, KAOS_PINS_WITH_FEED}},
	    {.kind = KAOS_INPUT_GPIO, .count = 3, .cells = {4, 0, 0}},
	    {.kind = KAOS_INPUT_GPIO, .count = 3, .cells = {5, 0, KAOS_GPIO_SUPPLY}},
	    {.kind = KAOS_INPUT_REGULATOR, .count = 1, .cells = {1}},
	    clock_of(2)};
	CHECK(b.feed(1, all).status == Status::Ok);
	CHECK_MSG(b.device.record == "GRPCC.r", "the order of a feed");
	CHECK(b.feed(1, all).status == Status::Ok && b.device.writes == 6);
	// A line belongs to one feed; a clock to many.
	CHECK(b.feed(2, {clock_of(1), all[4]}).status == Status::Busy && b.words[0] == 1);
	CHECK(b.feed(2, {clock_of(99)}).status == Status::NotFound);
	CHECK(b.turn(2, 0, false) == Status::NotAllowed); // it was not fed
	CHECK(b.feed(2, {clock_of(1)}).status == Status::Ok);
	CHECK(b.turn(2, 1, false) == Status::NotFound);
	CHECK(b.say(false, 2, KAOS_PROVIDER_RATE, {0, 1, 100}).status == Status::Busy);
	CHECK(b.say(false, 1, KAOS_PROVIDER_RATE, {7, 1, 100}).status == Status::Ok &&
	      b.words[0] == 100);
	CHECK(b.say(false, 1, KAOS_PROVIDER_RATE, {0, 1, 100}).status == Status::BadRequest);
	CHECK(b.say(false, 1, KAOS_PROVIDER_FEED, {3, 0}).status == Status::Unsupported);
	// A reset that two have is not held for one.
	CHECK(b.feed(3, {all[0]}).status == Status::Ok && b.turn(3, 0, false) == Status::Busy);
}

KTEST_CASE(provider, partial)
{
	std::vector<Item> items;
	items.reserve(20);
	for (uint32_t i = 0; i < 20; i++) {
		items.push_back(clock_of(i));
	}
	const std::vector<Item> a(items.begin(), items.begin() + 14),
	    c(items.begin() + 14, items.end());
	for (uint32_t at = 0; at < 20; at++) {
		Bench b;
		b.device.fail_at = at;
		CHECK(b.feed(1, a, KAOS_FEED_MORE).status == Status::Ok && b.device.writes == 0);
		CHECK(b.feed(1, c).status == Status::IoError && b.words[0] == at);
		// The next start says all of it again.
		(void)b.feed(1, a, KAOS_FEED_MORE);
		CHECK(b.feed(1, c).status == Status::Ok && b.device.writes == 20);
	}
}

KTEST_CASE(provider, adopt)
{
	Bench b;
	(void)b.feed(1, {clock_of(1), clock_of(2)});
	(void)b.feed(2, {clock_of(1)});
	(void)b.turn(1, 1, false);
	const uint32_t writes = b.device.writes;
	b.server = std::make_unique<ProviderServer>(b.device); // it starts again
	CHECK(b.feed(1, {clock_of(1), clock_of(2)}, KAOS_FEED_ADOPT).status == Status::Ok);
	CHECK(b.feed(2, {clock_of(1)}, KAOS_FEED_ADOPT).status == Status::Ok);
	CHECK(b.device.writes == writes && b.server->users(clock_of(1)) == 2);
	CHECK(b.turn(1, 0, false) == Status::Ok && b.device.state[Fake::key(clock_of(1))]);
	CHECK(!b.device.state[Fake::key(clock_of(2))] && b.turn(1, 1, true) == Status::Ok);
	CHECK(b.device.state[Fake::key(clock_of(2))]);
}

KTEST_CASE(clients, badges)
{
	const auto c = std::make_unique<Clients>();
	const auto badge = [](uint64_t serial, uint64_t index, uint64_t access) {
		return serial | index << KAOS_DEVICE_BADGE_INDEX_SHIFT |
		       access << KAOS_DEVICE_BADGE_ACCESS_SHIFT;
	};
	const uint64_t reader = badge(1, 3, KAOS_ACCESS_READ);
	const auto read = c->of(reader, KAOS_ACCESS_READ);
	CHECK(bool(read) && read.value != nullptr && read.value->index == 3);
	CHECK(c->of(reader, KAOS_ACCESS_WRITE).status == Status::NotAllowed);
	CHECK(c->of(uint64_t{KAOS_DEVICE_PEER} << KAOS_DEVICE_BADGE_KIND_SHIFT | 1, 0).status ==
	      Status::NotAllowed);
	// Its node goes and another comes in its place: badges up to 5 were for the first.
	uint32_t ends = 0;
	c->withdrawn(3, 5, [&](Client&) { ends++; });
	CHECK(ends == 1 && c->of(reader, 0).status == Status::Gone);
	CHECK(c->of(badge(5, 3, 7), 0).status == Status::Gone); // one that nobody had used yet
	CHECK(bool(c->of(badge(6, 3, 7), 0)) && bool(c->of(badge(4, 2, 7), 0)));
	uint64_t serial = 10;
	while (bool(c->of(badge(serial, 0, 7), 0))) {
		serial++;
	}
	CHECK(serial == 10 + kClientsMax - 2 && c->of(badge(serial, 0, 7), 0).status == Status::Limit);
	c->closed(badge(10, 0, 7), [&](Client&) { ends++; });
	CHECK(ends == 2 && bool(c->of(badge(serial, 0, 7), 0)));
}
