// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `pipe.hostile` (LLD-10.4 §8): the other side writes what it likes into the shared memory, between
// this side's calls and between any two of its steps. Nothing beyond the pipe is touched, no call
// goes on for ever, and no answer is longer than what was asked for.
#include "kaos/pipe/end.hpp"
#include "kaos/sync/native_world.hpp"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

using namespace kaos::pipe;

namespace {

const std::uint8_t* g_at;
std::size_t g_left;
std::byte* g_memory;

std::uint64_t some(std::size_t bytes)
{
	std::uint64_t v = 0;
	const std::size_t n = bytes < g_left ? bytes : g_left;
	std::memcpy(&v, g_at, n);
	g_at += n;
	g_left -= n;
	return v;
}
void need(bool ok)
{
	if (!ok) {
		std::abort();
	}
}
// One word, mostly of those that steer: the cursors, an entry or a link near the front.
void scribble()
{
	using L = Layout<Standard>;
	const std::uint64_t where = some(1);
	const std::size_t at[] = {L::kTail,
	                          L::kHead,
	                          L::kReadersWait,
	                          L::kWritersWait,
	                          L::kFree + where % 4 * 8,
	                          L::kNext + where % 8 * 8,
	                          L::kQueue + where % 8 * 8,
	                          L::kData + where % 8 * 8};
	const std::uint64_t old =
	    kaos::sync::NativeWorld::load(g_memory + at[where / 32], Order::relaxed);
	const std::uint64_t v = some(1) % 2 == 0 ? some(8) : old + some(1) - 128;
	std::memcpy(g_memory + at[where / 32], &v, 8);
}

struct World : kaos::sync::NativeWorld {
	using Base = kaos::sync::NativeWorld;
#ifdef KAOS_PIPE_FLAW_LENGTH
	static constexpr Flaws pipe_flaws{.length_trusted = true};
#endif
	static inline unsigned steps, next;
	static void step()
	{
		if (++steps == next && g_left != 0) {
			scribble();
			next = steps + 1 + unsigned(some(1) % 32);
		}
	}
	static std::uint64_t load(const void* p, Order o) { return step(), Base::load(p, o); }
	static bool cas(void* p, std::uint64_t e, std::uint64_t v, Order o)
	{
		return step(), Base::cas(p, e, v, o);
	}
};

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	static const std::unique_ptr<std::byte, decltype(&std::free)> memory(
	    static_cast<std::byte*>(std::aligned_alloc(4096, Layout<Standard>::kSize)), &std::free);
	g_memory = memory.get();
	std::memset(g_memory, 0, Layout<Standard>::kSize);
	g_left = 0;
	need(Queue<World>::format({g_memory, Layout<Standard>::kSize}));
	auto q = Queue<World>::attach({g_memory, Layout<Standard>::kSize});
	need(q.has_value());
	g_at = data;
	g_left = size;
	World::steps = 0;
	World::next = 1 + unsigned(some(1));
	while (q && g_left != 0) {
		const auto op = unsigned(some(1));
		const std::size_t n = op % 2 == 0 ? some(1) % 8 : some(2) % 5000;
		std::vector<std::byte> bytes(n, std::byte(op)); // as large as it says, for ASan
		switch (op / 2 % 8) {
		case 0:
		case 1:
		case 2:
			need(q->write(bytes, op / 16 % 2 == 0).bytes <= n);
			break;
		case 3:
		case 4:
		case 5:
			need(q->read(bytes, op / 16 % 2 == 0).bytes <= n);
			break;
		case 6:
			(void)q->write_mark();
			(void)q->prepare_wait(op / 16 % 2 == 0 ? Side::Readers : Side::Writers, n);
			(void)q->must_ring(op / 32 % 2 == 0 ? Side::Readers : Side::Writers);
			break;
		default:
			scribble();
		}
	}
	return 0;
}
