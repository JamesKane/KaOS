// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// ipi.kinds (LLD-01.4 §4.6.2, §8): two cores each post one kind to a third and raise its
// interrupt; it takes the interrupt whenever it is raised. No kind may be lost: whenever the
// interrupt is down and every sender is done, the kinds word is empty and all were delivered.
// The code is the kernel's ipi_post and ipi_collect. The hardware bit is a word; the raise and
// the clear are full fences around it, as the kernel's `fence` before the ecall and after the
// `csrc sip` are.
#include "../harness.hpp"
#include "kaos/check/checked_world.hpp"

#include <cstdint>
#include <cstdio>
#include <intc/intc.hpp>

namespace {

namespace in = kaos::core::intc;
using kaos::check::CheckedWorld;
using kaos::check::Model;
using kaos::check::Region;
using kaos::check::Result;
using kaos::model::Case;
using kaos::sync::Order;

struct FlawedWorld : CheckedWorld {
	static constexpr in::IpiFlaws ipi_flaws{.exchange_then_clear = true};
};

struct alignas(8) Shared {
	std::uint64_t raised;
	std::uint32_t kinds, pad;
};

template <class W> Result run()
{
	static Shared sh;
	static std::uint32_t got;
	const auto sender = [](in::IpiKind k) {
		return [k] {
			in::ipi_post<W>(&sh.kinds, k);
			W::fence(Order::seq_cst);
			W::store(&sh.raised, 1, Order::relaxed);
			kaos::check::kernel_add(0);
		};
	};
	Model m;
	m.name = "ipi.kinds";
	m.regions = {Region{std::as_writable_bytes(std::span(&sh, 1)), -1, false, "ipi"}};
	m.counters = 1;
	m.reset = [] {
		sh = {};
		got = 0;
	};
	m.threads = {sender(in::IpiKind::Kick), sender(in::IpiKind::Shootdown), [] {
		             // One trap per raise at most; a raise that found the bit up costs none.
		             for (std::int64_t seen = 0; seen < 2; seen++) {
			             kaos::check::kernel_wait_above(0, seen);
			             if (W::load(&sh.raised, Order::relaxed) == 0) {
				             continue;
			             }
			             got |= in::ipi_collect<W>(&sh.kinds, [] {
				             W::store(&sh.raised, 0, Order::relaxed);
				             W::fence(Order::seq_cst);
			             });
		             }
	             }};
	m.final = [](std::span<const bool> done,
	             std::span<const std::int64_t>) -> std::optional<std::string> {
		for (bool d : done) {
			if (!d) {
				return "a thread never finished";
			}
		}
		const auto left = std::uint32_t(kaos::check::peek(&sh.kinds));
		if (kaos::check::peek(&sh.raised) == 0 && left != 0) {
			return "a kind was lost: posted, with no interrupt left to take it";
		}
		if ((got | left) != 3) {
			return "a kind vanished";
		}
		return std::nullopt;
	};
	return kaos::check::check(m);
}

using E = Case::Expect;
// The case table: if it cannot be built, the run cannot start either.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case kCases[] = {
    {"ipi.kinds", E::pass, run<CheckedWorld>, nullptr, true},
    {"ipi.kinds.flaw.exchange-then-clear", E::flaw, run<FlawedWorld>, "a kind was lost"},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, kCases);
	} catch (...) {
		std::fputs("ipi: an exception ended the run\n", stderr);
		return 2;
	}
}
