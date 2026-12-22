// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The shootdown protocol on the hardware's own TLBs (LLD-01.5 §4.5-§4.8), in the debug kernel,
// before any user space exists:
//   rollover  every core switches at random among more spaces than there are ASIDs
//   remap     core 0 moves a page while every other core reads it: no freed frame is ever read
//   cross     every core moves its own page and shoots all the others, all at once
//   kernel    a kernel mapping changes under every core
// `kaos.test.shoot=skip` makes the answering cores skip their fences: the control.
#include "boot.hpp"
#include "console.hpp"
#include "harts.hpp"
#include "intc.hpp"
#include "kspace.hpp"
#include "ktest_kernel.hpp"
#include "time.hpp"
#include "trap_kernel.hpp"

#if KAOS_DEBUG

namespace kaos::crucible {

constinit SkipFences g_skip_fences = SkipFences::None; // tlb_flush*: read by the kernel's platform

namespace {

using ull = unsigned long long;

constexpr u32 SPACES = 20, TEST_ASID_BITS = 4; // 15 numbers
constexpr u32 SWITCHES = 1000, REMAPS = 200, CROSS = 50;
constexpr u32 POISON = 0xDEAD'DEAD;
constexpr uptr VA = layout::USER_BASE;

constinit sv::Space g_spaces[layout::MAX_CORES]{};
constinit u32 g_pages[layout::MAX_CORES]{}; // the frame mapped at VA in each
constinit u32 g_n = 0;                      // spaces in use
constinit const char* g_bad = nullptr;
constinit u64 g_bad_value = 0;
constinit u32 g_stop = 0, g_reading = 0;
constinit uptr g_kva = 0;
constinit u32 g_kva_want = 0;

void bad(const char* what, u64 value)
{
	if (__atomic_exchange_n(&g_bad, what, __ATOMIC_RELAXED) == nullptr) {
		g_bad_value = value;
	}
}

u32* page(u32 pfn)
{
	return static_cast<u32*>(phys_to_virt(mem::pa_of(pfn)));
}
void put(u32 pfn, u32 v)
{
	__atomic_store_n(page(pfn), v, __ATOMIC_RELAXED);
}
u32 fresh()
{
	const u32 p = frame_alloc(true);
	if (p == 0) {
		kpanic("shoot self-test: no frame", 0);
	}
	return p;
}
void map_page(u32 i, u32 pfn)
{
	KernelPhys ph;
	FrameTables al;
	if (sv::map(g_spaces[i], ph, al, VA, mem::pa_of(pfn), PAGE_SIZE, sv::ProtR | sv::ProtW,
	            sv::Attr::Cached, 0, false) != sv::Status::ok) {
		kpanic("shoot self-test: map", i);
	}
	g_pages[i] = pfn;
}
void unmap_page(u32 i, sv::Gather& g)
{
	KernelPhys ph;
	FrameTables al;
	(void)sv::unmap(g_spaces[i], ph, al, VA, PAGE_SIZE, g);
}
// The page's frame, poisoned as its next user would overwrite it.
void poison_leaf(u64 entry)
{
	put(u32(entry >> 12), POISON);
}
void free_leaf(u64 entry)
{
	frame_free(u32(entry >> 12));
}

void make_spaces(u32 n)
{
	g_n = n;
	for (u32 i = 0; i < n; i++) {
		if (space_create(g_spaces[i], 1) != sv::Status::ok) {
			kpanic("shoot self-test: space", i);
		}
		const u32 p = fresh();
		put(p, i + 1);
		map_page(i, p);
	}
}
void drop_spaces()
{
	for (u32 i = 0; i < g_n; i++) {
		space_destroy(g_spaces[i], free_leaf);
	}
}

void expect_mark(u32 i)
{
	u32 got = 0;
	if (user_load_u32(VA, &got).status != 0 || got != i + 1) {
		bad("a space showed another's page", u64(got) << 32 | i);
	}
}

void switch_at_random(u32 core)
{
	u32 x = 0x9E37'79B9 * (core + 1);
	for (u32 n = 0; n < SWITCHES; n++) {
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		const u32 i = x % g_n;
		g_tlb.switch_to(g_spaces[i]);
		expect_mark(i);
		g_tlb.answer_remote();
		expect_mark(i);
	}
}

// Core 0 remaps g_spaces[0]'s page with a rising value; the others see it rise and never POISON.
void remap(u32 core)
{
	sv::Space& s = g_spaces[0];
	g_tlb.switch_to(s);
	if (core != 0) {
		KernelPhys ph;
		u32 last = 0;
		__atomic_fetch_add(&g_reading, 1, __ATOMIC_RELEASE);
		while (__atomic_load_n(&g_stop, __ATOMIC_ACQUIRE) == 0) {
			u32 got = 0;
			if (user_load_u32(VA, &got).status != 0) {
				(void)g_tlb.fix_spurious(s, ph, VA, false, false);
			} else if (got == POISON || got < last) {
				bad("a core read a page after its frame was freed", got);
			} else {
				last = got;
			}
			intc_dispatch(read_sip());
		}
		return;
	}
	const u32 others = u32(__builtin_popcountll(started_cores())) - 1;
	while (__atomic_load_n(&g_reading, __ATOMIC_ACQUIRE) != others) {
		poll_remote_work();
	}
	FrameTables al;
	sv::Gather g;
	u32 spare = fresh();
	for (u32 n = 2; n < REMAPS + 2; n++) {
		const u32 old = g_pages[0];
		unmap_page(0, g);
		g_tlb.finish(g, al, s.domain, poison_leaf);
		put(spare, n);
		map_page(0, spare);
		spare = old;
	}
	frame_free(spare);
	__atomic_store_n(&g_stop, 1, __ATOMIC_RELEASE);
}

void visit_all(u32)
{
	for (u32 i = 0; i < g_n; i++) {
		g_tlb.switch_to(g_spaces[i]);
		expect_mark(i);
	}
}
void cross(u32 core)
{
	FrameTables al;
	sv::Gather g;
	g_tlb.switch_to(g_spaces[core]);
	for (u32 n = 0; n < CROSS; n++) {
		const u32 p = fresh();
		put(p, core + 1);
		unmap_page(core, g);
		g_tlb.finish(g, al, 1, free_leaf);
		map_page(core, p);
		expect_mark(core);
	}
}

void read_kva(u32)
{
	const u32 got = __atomic_load_n(reinterpret_cast<const u32*>(g_kva), __ATOMIC_RELAXED);
	if (got != g_kva_want) {
		bad("a kernel mapping changed and a core still has the old one", got);
	}
}

void kernel_change()
{
	const u32 a = fresh(), b = fresh();
	put(a, 1);
	put(b, 2);
	sv::Gather g;
	for (const u32 p : {a, b}) {
		g_kva = scratch_map(mem::pa_of(p), PTE_KERN_RO);
		g_kva_want = *page(p);
		g.n = 0;
		g.record(g_kva);
		g_tlb.flush(g);
		(void)on_each_core(read_kva);
	}
	scratch_unmap();
	g_tlb.flush(g);
	frame_free(a);
	frame_free(b);
}

void flush_everything(u32)
{
	tlb_flush_all();
}

} // namespace

void shoot_selftest(const boot::BootFacts& f, u32 asid_bits)
{
	char opt[8] = "";
	const bool skip = test_option(f, "kaos.test.shoot=", opt, sizeof(opt)) && opt[0] == 's';
	const u32 cores = u32(__builtin_popcountll(started_cores()));

	// With few numbers: rollovers while every core switches. Then the real width again, on TLBs
	// with nothing left from the test's generations.
	g_tlb.init(asid_bits < TEST_ASID_BITS ? asid_bits : TEST_ASID_BITS, cores);
	make_spaces(SPACES);
	(void)on_each_core(switch_at_random);
	const u64 rollovers = g_tlb.rollovers();
	drop_spaces();
	g_tlb.init(asid_bits, cores);
	(void)on_each_core(flush_everything);

	g_skip_fences = skip ? SkipFences::ButCore0s : SkipFences::None;
	make_spaces(64 - u32(__builtin_clzll(started_cores()))); // by core number: a core may be absent
	(void)on_each_core(remap);
	put(g_pages[0], 1);
	(void)on_each_core(visit_all);
	(void)on_each_core(cross);
	(void)on_each_core(visit_all);
	kernel_change();
	g_skip_fences = SkipFences::None;
	drop_spaces();

	// Requests core 0 answered while it polled: their interrupts are still up, and the trap
	// self-test counts the ones it takes. Every sender has returned from its SBI call; the
	// firmware's own handler may need a moment more.
	for (const u64 end = core_clock().now() + 1'000'000; core_clock().now() < end;) {
		intc_dispatch(read_sip());
	}

	u64 sent = 0, answered = 0;
	KernelTlbPlatform p;
	for (u64 m = started_cores(); m != 0; m &= m - 1) {
		const core::mm::CoreTlb& c = p.core_tlb(u32(__builtin_ctzll(m)));
		sent += c.sent;
		answered += c.answered;
	}
	if (g_bad == nullptr && cores > 1 && (rollovers == 0 || answered < sent)) {
		bad("too few rollovers or answers", rollovers);
	}
	if (g_bad != nullptr) {
		console::printf("shoot self-test: %s (%llx)\n", g_bad, ull(g_bad_value));
	}
	console::printf("KaOS shoot: cores=%u rollovers=%llu sent=%llu answered=%llu selftest=%s\n",
	                cores, ull(rollovers), ull(sent), ull(answered), g_bad ? "FAIL" : "ok");
	if (g_bad != nullptr) {
		kpanic(g_bad, g_bad_value);
	}
}

} // namespace kaos::crucible

#endif
