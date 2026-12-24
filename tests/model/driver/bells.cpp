// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// device.block (LLD-05.4 §4.2, §8): data arrives at any point between a client's look and the
// arming of its bell. The client must get it: a bell that is not rung is a wait that nothing ends.
// The code is GenericServer's look_and_arm and disarm; the bell is a counter, as its Signal is.
#include "../harness.hpp"
#include "kaos/check/checked_world.hpp"

#include <cstdint>
#include <cstdio>
#include <kaos/driver/arming.hpp>

namespace {

using kaos::check::CheckedWorld;
using kaos::check::Model;
using kaos::check::Region;
using kaos::check::Result;
using kaos::model::Case;
using kaos::sync::Order;

struct World : CheckedWorld {
	static constexpr Order kRelaxed = Order::relaxed;
	static std::uint32_t load(const std::uint32_t* at, Order order)
	{
		return static_cast<std::uint32_t>(CheckedWorld::load(at, order));
	}
};
struct Shared { // a cell of the checker for each
	std::uint64_t lock;
	alignas(8) std::uint32_t armed;
	alignas(8) std::uint32_t data;
};
Shared g_shared;
std::uint32_t g_got;

struct Locked {
	explicit Locked(std::uint64_t* lock) : lock_(lock) { World::lock(lock); }
	~Locked() { World::unlock(lock_); }
	Locked(const Locked&) = delete;
	Locked& operator=(const Locked&) = delete;

  private:
	std::uint64_t* lock_;
};
struct NoLock {
	explicit NoLock(std::uint64_t*) {}
};

constexpr std::uint32_t kPieces = 2;

template <class Guard> Result run()
{
	Model m;
	m.name = "device.block";
	m.regions = {
	    Region{std::as_writable_bytes(std::span(&g_shared, 1)), -1, false, "generic server"}};
	m.counters = 1;
	m.reset = [] {
		g_shared = {};
		g_got = 0;
	};
	m.threads = {[] { // the client's calls, and its wait
		             for (std::int64_t rung = 0; g_got < kPieces;) {
			             const std::uint32_t there = kaos::driver::look_and_arm<World, Guard>(
			                 &g_shared.lock, g_shared.armed, true,
			                 [] { return World::load(&g_shared.data, Order::acquire); },
			                 [](std::uint32_t n) { return n == g_got; });
			             if (there != g_got) {
				             g_got = there;
				             continue;
			             }
			             kaos::check::kernel_wait_above(0, rung++);
		             }
	             },
	             [] { // the line's thread
		             for (std::uint32_t i = 1; i <= kPieces; i++) {
			             World::store(&g_shared.data, i, Order::release);
			             const Guard guard(&g_shared.lock);
			             if (kaos::driver::disarm<World>(g_shared.armed)) {
				             kaos::check::kernel_add(0);
			             }
		             }
	             }};
	m.final = [](std::span<const bool> done,
	             std::span<const std::int64_t>) -> std::optional<std::string> {
		if (!done[0]) {
			return "a wait that nothing ends";
		}
		return done[1] ? std::nullopt : std::optional<std::string>("the line's thread is stuck");
	};
	return kaos::check::check(m);
}

using E = Case::Expect;
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case kCases[] = {
    {"device.block", E::pass, run<Locked>, nullptr, true},
    {"device.block.flaw.no-lock", E::flaw, run<NoLock>, "a wait that nothing ends"},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, kCases);
	} catch (...) {
		std::fputs("bells: an exception ended the run\n", stderr);
		return 2;
	}
}
