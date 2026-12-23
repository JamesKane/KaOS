// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the hardware objects (LLD-02.6) ask of the machine: which physical pages a window may cover
// (§4.1), what a device reaches (§4.6), and the console's handover (HLD-01 §4.11). The lines' side
// is in intc.cpp.
#include "console.hpp"
#include "facts/facts.hpp"
#include "kmem.hpp"
#include "ktest_kernel.hpp"
#include "kthreads.hpp"
#include "sbi.hpp"
#include "time.hpp"

#include <crucible/barrier.hpp>

namespace kaos::crucible {
namespace {

constinit const boot::BootFacts* g_hw_facts = nullptr;
constinit u32 g_utc_lock = 0;

} // namespace

void hw_init(const boot::BootFacts& f)
{
	g_hw_facts = &f;
#if KAOS_DEBUG
	char v[8] = "";
	cache::skip_cleans(test_option(f, "kaos.test.cleans=", v, sizeof(v)) && v[0] == 'n');
#endif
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
// For a lease without a spec: every device to all of RAM, at the addresses the CPU uses.
bool KernelPlatform::stream_facts(u64 /*device_id*/, core::hw::Reach& reach)
{
	reach = {.nwin = 1, .reserved = 0, .win = {{0, ~u64{0}, 0}, {}}};
	return cache::facts().coherent_dma;
}
bool KernelPlatform::stream_hidden([[maybe_unused]] u64 device_id)
{
#if KAOS_DEBUG
	char v[24] = "";
	if (test_option(*g_hw_facts, "kaos.test.noncoherent=", v, sizeof(v))) {
		u64 id = 0;
		for (const char* c = v; *c >= '0' && *c <= '9'; c++) {
			id = id * 10 + u64(*c - '0');
		}
		return id == device_id;
	}
#endif
	return false;
}
// §8.4 of LLD-01.3: what was maintained for a device the caches do not see, from its stream's start
// to its end. A test knows how much that must be.
void KernelPlatform::stream_over(u64 device_id, bool coherent)
{
#if KAOS_DEBUG
	if (!coherent) {
		const cache::Done d = cache::done();
		console::printf("KaOS handover: device=%lu cleaned=%lu flushed=%lu\n", device_id, d.cleaned,
		                d.flushed);
	}
#else
	(void)device_id;
	(void)coherent;
#endif
}
bool KernelPlatform::system_reset_works()
{
#if KAOS_DEBUG
	char v[8] = ""; // the test's control
	if (test_option(*g_hw_facts, "kaos.test.srst=", v, sizeof(v))) {
		return false;
	}
#endif
	return !g_hw_facts->srst_broken && console::sbi().srst;
}
void KernelPlatform::system_reset(u32 type)
{
	console::drain();
	(void)sbi_call(EID_SRST, 0, type, 0); // no reason
}
void KernelPlatform::clock_set(u64 seconds, u64 nanoseconds)
{
	const object::TicketGuard<KernelWorld> g(&g_utc_lock, object::kRankLeaf);
	core::publish_utc<KernelWorld>(support(), seconds, nanoseconds, time_now());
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
