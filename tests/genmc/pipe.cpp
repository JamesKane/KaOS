// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// lib/pipe under GenMC: a reader copies half of an entry, another takes the rest and frees the
// chunk, and a writer fills it again. The exchange on `head` must fail then, or the copy have been
// in time.
//   FLAW   0 none; 1 the exchange on `head` does not release: the copy may come after it, which
//          tests/model/pipe cannot show
// GenMC has no llvm.umin, which the optimiser makes of a minimum.
#define KAOS_PIPE_LEAST [[clang::optnone, gnu::noinline]]
#include "genmc_world.hpp"
#include "kaos/pipe/queue.hpp"

using namespace genmc;

#ifndef FLAW
#define FLAW 0
#endif

namespace {

struct Shape {
	static constexpr u64 kEntries = 2, kChunks = 1, kChunkBytes = 16, kWhole = 16;
	static constexpr std::size_t kLine = 16, kPage = 8;
};
using Layout = kaos::pipe::Layout<Shape>;
alignas(8) std::byte g_memory[Layout::kSize];

struct World : GenmcWorld {
	// GenMC has no `freeze` either, which a loaded value gets, and a function's result does not.
	[[gnu::noinline]] static u64 load(const void* p, Order o) { return GenmcWorld::load(p, o); }
	static bool cas(void* p, u64 expect, u64 want, Order)
	{
		if (FLAW == 1 && p == g_memory + Layout::kHead) {
			return __atomic_compare_exchange_n(at(p), &expect, want, false, __ATOMIC_ACQUIRE,
			                                   __ATOMIC_RELAXED);
		}
		return __atomic_compare_exchange_n(at(p), &expect, want, false, __ATOMIC_ACQ_REL,
		                                   __ATOMIC_RELAXED);
	}
	static u64 fetch_or(void* p, u64 v, Order)
	{
		return __atomic_fetch_or(at(p), v, __ATOMIC_RELEASE);
	}
	static u64 fetch_and(void* p, u64 v, Order)
	{
		return __atomic_fetch_and(at(p), v, __ATOMIC_ACQUIRE);
	}
	// 32 bits are not used.
	static std::uint32_t load32(const std::uint32_t*, Order) { return 0; }
	static void store32(std::uint32_t*, std::uint32_t, Order) {}
	static std::uint32_t fetch_add32(std::uint32_t*, std::uint32_t, Order) { return 0; }
	static std::uint32_t fetch_or32(std::uint32_t*, std::uint32_t, Order) { return 0; }
	static std::uint32_t exchange32(std::uint32_t*, std::uint32_t, Order) { return 0; }
	// The data: a reader may lose the race, so each word is an access of its own.
	static void copy(void* to, const void* from, std::size_t n)
	{
		for (std::size_t i = 0; i < n / 8; i++) {
			__atomic_store_n(at(to) + i, __atomic_load_n(at(from) + i, __ATOMIC_RELAXED),
			                 __ATOMIC_RELAXED);
		}
	}
};

using Queue = kaos::pipe::Queue<World, Shape>;
u64 g_times[4]; // that each word was read

void put(u64 first)
{
	auto q = Queue::attach(g_memory);
	assert(q);
	const u64 words[2] = {first, first + 1};
	const kaos::pipe::Moved m = q->write(std::as_bytes(std::span(words)), true);
	if (m.bytes == 0) { // no chunk was free
		__atomic_fetch_add(&g_times[first], 1, __ATOMIC_RELAXED);
		__atomic_fetch_add(&g_times[first + 1], 1, __ATOMIC_RELAXED);
	}
}
bool get()
{
	auto q = Queue::attach(g_memory);
	assert(q);
	u64 word = 0;
	if (q->read(std::as_writable_bytes(std::span(&word, 1)), true).bytes == 0) {
		return false;
	}
	assert(word < 4 && __atomic_fetch_add(&g_times[word], 1, __ATOMIC_RELAXED) == 0);
	return true;
}
void* write(void*)
{
	put(2);
	return nullptr;
}
void* read(void*)
{
	(void)get();
	return nullptr;
}

} // namespace

int main()
{
	Queue::format(g_memory);
	put(0);
	pthread_t w, a, b;
	pthread_create(&w, nullptr, write, nullptr);
	pthread_create(&a, nullptr, read, nullptr);
	pthread_create(&b, nullptr, read, nullptr);
	pthread_join(w, nullptr);
	pthread_join(a, nullptr);
	pthread_join(b, nullptr);
	for (int i = 0; i < 4 && get(); i++) {
	}
	for (u64& times : g_times) {
		assert(__atomic_load_n(&times, __ATOMIC_RELAXED) == 1);
	}
}
