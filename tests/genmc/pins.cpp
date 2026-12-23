// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// lib/object's pins and two-part destroy under GenMC: `s2.*` of tests/model/object/s2.cpp. An owner
// destroys the object, waits for its slot and makes the next in it; readers take steps by a
// generation; a waiter queues while pinned, and part 2 must wake it.
//   SCENARIO  1 a reader and a waiter; 2 two readers; 3 two deaths and a reader; 4 a pin field at
//   its limit FLAW      0 none; 1 unpin without its release; 2 try_pin without its acquire; 3
//   create without its
//             release; 4 free ignoring pins; 5 check, then count; 6 the claim by equality; 7 part 2
//             skipped on the last unpin; 8 the queue drained in part 1; 9 no guard on the pin field
#include "kaos/object/pins.hpp"

#include "genmc_world.hpp"

using namespace genmc;
using kaos::object::PinFlaws;
using kaos::object::PinResult;
using kaos::object::Slot;

#ifndef FLAW
#define FLAW 0
#endif

namespace {

Slot g_slot;
u64 g_scrubs; // of part 2, a plain word: two at once would be a race

struct World : GenmcWorld {
	static constexpr PinFlaws pin_flaws{
	    .check_then_count = FLAW == 5,
	    .free_ignoring_pins = FLAW == 4,
	    .drain_in_part1 = FLAW == 8,
	    .skip_part2_on_last_unpin = FLAW == 7,
	    .equality_claim = FLAW == 6,
	    .no_pin_guard = FLAW == 9,
#if SCENARIO == 4
	    .pin_bits = 2,
	    .pin_headroom = 2,
#endif
	};
	static u64 fetch_add(void* p, u64 v, Order o)
	{
		if (FLAW == 1 && v == ~u64{0}) {
			o = Order::acquire;
		} else if ((FLAW == 2 && v == 1) || (FLAW == 3 && o == Order::release)) {
			o = Order::relaxed;
		}
		return GenmcWorld::fetch_add(p, v, o);
	}
	static void scrub(Slot*) { g_scrubs = g_scrubs + 1; }
};
constexpr PinFlaws F = kaos::object::pin_flaws_of<World>();

constexpr u64 contents(u64 generation)
{
	return 111 * generation;
}

// One step: what is pinned holds what its generation was made with. That is looked at once the pin
// is gone: a branch on it before would order the load, which the library does not ask of its
// callers.
void step(u64 generation, bool queue = false)
{
	if (kaos::object::try_pin<World>(g_slot, generation) != PinResult::pinned) {
		return;
	}
	const u64 heard = World::heard(kaos::object::kWakeWaiters);
	const u64 seen = World::load(&g_slot.data, Order::relaxed);
	if (queue) {
		World::fetch_add(&g_slot.waiters, 1, Order::relaxed);
	}
	kaos::object::unpin<World>(g_slot);
	if (queue) {
		World::sleep(kaos::object::kWakeWaiters, heard);
	}
	assert(seen == contents(generation));
}
void* reader(void*)
{
	constexpr u64 kFirst = SCENARIO == 3 ? 2 : 1;
	step(kFirst);
	step(kFirst + 1);
	return nullptr;
}
[[maybe_unused]] void* waiter(void*)
{
	step(1, true);
	return nullptr;
}
[[maybe_unused]] void* once(void*)
{
	step(1);
	return nullptr;
}
[[maybe_unused]] void* at_the_limit(void*)
{
	assert(kaos::object::try_pin<World>(g_slot, 1) == PinResult::limit);
	return nullptr;
}
[[maybe_unused]] void* observer(void*)
{
	assert((World::load(&g_slot.state, Order::acquire) & F.dead()) == 0);
	return nullptr;
}

} // namespace

int main()
{
	g_slot.state = F.gen_one();
	g_slot.data = contents(1);
	pthread_t t[3];
#if SCENARIO == 4
	g_slot.state += F.pin_limit(); // held by others
	pthread_create(&t[0], nullptr, at_the_limit, nullptr);
	pthread_create(&t[1], nullptr, at_the_limit, nullptr);
	pthread_create(&t[2], nullptr, observer, nullptr);
	for (pthread_t i : t) {
		pthread_join(i, nullptr);
	}
	assert(g_slot.state == F.gen_one() + F.pin_limit());
#else
	constexpr u64 kDeaths = SCENARIO == 3 ? 2 : 1;
	constexpr int kOthers = SCENARIO == 3 ? 1 : 2;
	pthread_create(&t[0], nullptr, reader, nullptr);
	if (kOthers == 2) {
		pthread_create(&t[1], nullptr, SCENARIO == 1 ? waiter : once, nullptr);
	}
	for (u64 g = 1; g <= kDeaths; g++) {
		kaos::object::destroy<World>(g_slot);
		while (World::load(&g_slot.free, Order::acquire) == 0) { // what publishes the slot
		}
		assert(kaos::object::create<World>(g_slot, contents(g + 1)) == g + 1);
	}
	for (int i = 0; i < kOthers; i++) {
		pthread_join(t[i], nullptr);
	}
	assert(g_scrubs == kDeaths);
	assert(g_slot.state == (kDeaths + 1) * F.gen_one() && g_slot.data == contents(kDeaths + 1));
#endif
}
