// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// lib/ring under GenMC: `s1.*` of tests/model/ring/s1.cpp, a producer and a consumer that sleep on
// a doorbell each. Every entry comes once, in order and whole, and nobody sleeps for ever.
//   SLOTS, ENTRIES  the shape
//   FLAW            0 none; 1 `head` published relaxed; 2 `head` read relaxed; 3 `tail` published
//                   relaxed; 4 `tail` read relaxed; 5 no fences; 6 no re-check before a sleep
#include "kaos/ring/ring.hpp"

#include "genmc_world.hpp"

using namespace genmc;
using kaos::ring::Wait;
namespace layout = kaos::ring::layout;

#ifndef FLAW
#define FLAW 0
#endif

namespace {

constexpr std::size_t kSlot = 16, kSize = layout::slots + kSlot * SLOTS;
alignas(128) std::byte g_producer[kSize];
alignas(128) std::byte g_consumer[kSize];

struct World : GenmcWorld {
	static constexpr kaos::ring::RingFlaws ring_flaws{.no_recheck = FLAW == 6};
	static u64 load(const void* p, Order o)
	{
		if ((FLAW == 2 && p == g_consumer + layout::head) ||
		    (FLAW == 4 && p == g_producer + layout::tail)) {
			o = Order::relaxed;
		}
		return GenmcWorld::load(p, o);
	}
	static void store(void* p, u64 v, Order o)
	{
		if ((FLAW == 1 && p == g_consumer + layout::head) ||
		    (FLAW == 3 && p == g_producer + layout::tail)) {
			o = Order::relaxed;
		}
		GenmcWorld::store(p, v, o);
	}
	static void fence(Order o)
	{
		if (FLAW != 5) {
			GenmcWorld::fence(o);
		}
	}
};
using Producer = kaos::ring::Producer<World>;
using Consumer = kaos::ring::Consumer<World>;

void* produce(void*)
{
	auto ring = Producer::attach(g_producer, kSize, g_consumer, kSize, kSlot, 7);
	assert(ring);
	u64 sent = 0;
	while (sent < ENTRIES) {
		if (ring->space() == 0) {
			const u64 heard = World::heard(1);
			if (ring->prepare_wait(1) == Wait::sleep) {
				World::sleep(1, heard);
				ring->end_wait();
			}
			continue;
		}
		const u64 entry[2] = {sent + 1, ~(sent + 1)};
		ring->put(0, entry);
		if (ring->publish(1)) {
			World::signal(0);
		}
		sent++;
	}
	assert(!ring->broken());
	return nullptr;
}

void* consume(void*)
{
	auto ring = Consumer::attach(g_consumer, kSize, g_producer, kSize, kSlot, 7);
	assert(ring);
	u64 got = 0;
	while (got < ENTRIES) {
		const u64 ready = ring->ready();
		if (ready == 0) {
			const u64 heard = World::heard(0);
			if (ring->prepare_wait(1) == Wait::sleep) {
				World::sleep(0, heard);
				ring->end_wait();
			}
			continue;
		}
		for (u64 i = 0; i < ready; i++) {
			u64 entry[2];
			ring->get(i, entry);
			assert(entry[0] == got + i + 1 && entry[1] == ~entry[0]); // stale, or torn
		}
		got += ready;
		if (ring->release(ready)) {
			World::signal(1);
		}
	}
	assert(!ring->broken());
	return nullptr;
}

} // namespace

int main()
{
	Producer::format(g_producer, kSize, kSlot, SLOTS, 7);
	Consumer::format(g_consumer, kSize);
	pthread_t p, c;
	pthread_create(&p, nullptr, produce, nullptr);
	pthread_create(&c, nullptr, consume, nullptr);
	pthread_join(p, nullptr);
	pthread_join(c, nullptr);
}
