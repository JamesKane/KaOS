// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the hardware objects (LLD-02.6) ask of the machine: which physical pages a window may cover
// (§4.1), and the console's handover (HLD-01 §4.11). The lines' side is in intc.cpp.
#include "console.hpp"
#include "facts/facts.hpp"
#include "kmem.hpp"
#include "kthreads.hpp"

#include <crucible/barrier.hpp>

namespace kaos::crucible {
namespace {

constinit const boot::BootFacts* g_hw_facts = nullptr;

} // namespace

void hw_init(const boot::BootFacts& f)
{
	g_hw_facts = &f;
}

bool KernelPlatform::svpbmt()
{
	return cache::facts().svpbmt;
}
bool KernelPlatform::window_allowed(u64 pa, u64 bytes)
{
	return !boot::kernel_owned(*g_hw_facts, pa, bytes) && !dmap_covers(pa, bytes);
}
bool KernelPlatform::console_covers(u64 pa, u64 bytes)
{
	const boot::ConsoleFacts& c = g_hw_facts->console;
	return c.kind != boot::ConsoleKind::None && pa < c.base + (c.size != 0 ? c.size : 1) &&
	       c.base < pa + bytes;
}
void KernelPlatform::console_yield()
{
	console::yield();
}
void KernelPlatform::console_resume()
{
	console::resume();
}
u64 KernelPlatform::lease_quiesce_ns()
{
	const u32 ms = g_hw_facts->opt.lease_quiesce_ms;
	return u64(ms != 0 ? ms : boot::LEASE_QUIESCE_MS) * 1'000'000;
}
// The facts have no framebuffer yet (LLD-01.6): a zeroed record says there is none.
void KernelPlatform::platform_fb(kaos_platform_fb&)
{
}

} // namespace kaos::crucible
