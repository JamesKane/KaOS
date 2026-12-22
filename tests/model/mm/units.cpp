// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-02.4 §8.2's M-5 and M-6, on the frames' holding units (kaos/memory/units.hpp).
//
// mm.m5: one frame, held by an object and mapped once. One core unmaps it, one maps it by a fault
// and unmaps it again, one takes it out of the object: it is freed once, when no count is left,
// and nobody reaches it after that.
// mm.m5.loan: the same frame, on loan and mapped by nobody. One core ends the loan, one lends it
// again and ends that, one takes it out of the object.
// mm.m6: three cores add at a count's limit: a refused add leaves nothing behind.
#include "../harness.hpp"
#include "kaos/check/checked_world.hpp"

#include <cstdint>
#include <cstdio>
#include <kaos/memory/units.hpp>

namespace {

namespace mem = kaos::mem;
namespace ck = kaos::check;
using ck::CheckedWorld;
using ck::Model;
using ck::Region;
using ck::Result;
using kaos::model::Case;
using mem::Order;
using mem::Pfn;
using mem::u32;
using mem::u64;

constexpr Pfn kPage = 7;
constexpr u32 kLimit = ~u32{0} - mem::count_headroom(3);

struct Memory {
	mem::Frame record;
	u64 lock; // the object's
};
Memory g_mem;
Pfn g_index; // the object's one page, under its lock
u32 g_freed;

struct World : CheckedWorld {
	static mem::Frame* frame(Pfn p)
	{
		ck::observe(g_freed);
		ck::expect(p == kPage && g_freed == 0, "a frame was reached after its free");
		return &g_mem.record;
	}
	static u64 node_load(Pfn, unsigned) { return 0; }
	static void node_store(Pfn, unsigned, u64) {}
	static void zero_frame(Pfn) {}
	static Pfn alloc(bool) { return mem::kNoPfn; }
	static void free(Pfn)
	{
		g_freed++;
		ck::expect(g_freed == 1, "a frame was freed twice");
	}
	static u32 count_limit() { return kLimit; }
};
struct NoUndo : World {
	static constexpr mem::UnitFlaws unit_flaws{.no_undo = true};
};

void start(u32 map_refs, u32 sharers)
{
	g_mem = {};
	g_mem.record.map_refs = map_refs;
	g_mem.record.sharers = sharers;
	g_index = kPage;
	g_freed = 0;
}
Model model(const char* name)
{
	Model m;
	m.name = name;
	m.regions = {Region{std::as_writable_bytes(std::span(&g_mem, 1)), -1, false, "frame"}};
	return m;
}
bool all(std::span<const bool> done)
{
	for (const bool d : done) {
		if (!d) {
			return false;
		}
	}
	return true;
}

enum class Fault : std::uint8_t {
	kernel,
	unit_late,    // the entry is counted under the lock, its unit added after it
	map_unlocked, // the page is found under the lock, and mapped after it
};

template <Fault F> bool map_it()
{
	using W = World;
	W::lock(&g_mem.lock);
	const Pfn p = g_index;
	ck::observe(p);
	bool mapped = false, first = false;
	if (p != mem::kNoPfn && F == Fault::kernel) {
		mapped = mem::map_ref<W>(p);
	} else if (p != mem::kNoPfn && F == Fault::unit_late) {
		first = W::fetch_add32(&W::frame(p)->map_refs, 1, Order::relaxed) == 0;
		mapped = true;
	}
	W::unlock(&g_mem.lock);
	if (first) {
		mapped = mem::hold<W>(p);
	}
	if (p != mem::kNoPfn && F == Fault::map_unlocked) {
		mapped = mem::map_ref<W>(p);
	}
	return mapped;
}

template <Fault F> Result m5_loan()
{
	using W = World;
	Model m = model("mm.m5.loan");
	m.reset = [] {
		start(0, 2);
		g_mem.record.dma_loans = 1;
	};
	m.threads = {[] { mem::unloan<W>(kPage); },
	             [] {
		             W::lock(&g_mem.lock);
		             const Pfn p = g_index;
		             ck::observe(p);
		             bool lent = p != mem::kNoPfn && F == Fault::kernel && mem::loan<W>(p);
		             W::unlock(&g_mem.lock);
		             if (p != mem::kNoPfn && F == Fault::map_unlocked) {
			             lent = mem::loan<W>(p);
		             }
		             if (lent) {
			             (void)W::frame(kPage); // the device's use of it
			             mem::unloan<W>(kPage);
		             }
	             },
	             [] {
		             W::lock(&g_mem.lock);
		             g_index = mem::kNoPfn;
		             mem::drop_page<W>(kPage);
		             W::unlock(&g_mem.lock);
	             }};
	m.final = [](std::span<const bool> done,
	             std::span<const std::int64_t>) -> std::optional<std::string> {
		if (!all(done)) {
			return "a thread never finished";
		}
		if (g_freed != 1 || ck::peek(&g_mem.record) != 0 ||
		    mem::Meta::unpack(ck::peek(&g_mem.record.link)).dma_loans != 0) {
			return "the frame was not freed, or counts are left";
		}
		return std::nullopt;
	};
	return ck::check(m);
}

template <Fault F> Result m5()
{
	using W = World;
	Model m = model("mm.m5");
	m.reset = [] { start(1, 2); };
	m.threads = {[] { mem::map_unref<W>(kPage); },
	             [] {
		             if (map_it<F>()) {
			             (void)W::frame(kPage); // the program's use of it
			             mem::map_unref<W>(kPage);
		             }
	             },
	             [] {
		             W::lock(&g_mem.lock);
		             g_index = mem::kNoPfn;
		             mem::drop<W>(kPage);
		             W::unlock(&g_mem.lock);
	             }};
	m.final = [](std::span<const bool> done,
	             std::span<const std::int64_t>) -> std::optional<std::string> {
		if (!all(done)) {
			return "a thread never finished";
		}
		if (g_freed != 1 || ck::peek(&g_mem.record) != 0) {
			return "the frame was not freed, or counts are left";
		}
		return std::nullopt;
	};
	return ck::check(m);
}

// Units and entries are each one below the limit, so at most one core has one more at a time.
template <class W> Result m6()
{
	Model m = model("mm.m6");
	m.reset = [] { start(kLimit - 1, kLimit - 1); };
	const auto unit = [] {
		if (mem::hold<W>(kPage)) {
			mem::drop<W>(kPage);
		}
	};
	const auto entry = [] {
		if (mem::map_ref<W>(kPage)) {
			mem::map_unref<W>(kPage);
		}
	};
	m.threads = {[=] {
		             unit();
		             entry();
	             },
	             [=] {
		             entry();
		             unit();
	             },
	             unit};
	m.final = [](std::span<const bool> done,
	             std::span<const std::int64_t>) -> std::optional<std::string> {
		if (!all(done)) {
			return "a thread never finished";
		}
		if (ck::peek(&g_mem.record) != mem::counts_word(kLimit - 1, kLimit - 1)) {
			return "a refused add stayed";
		}
		return std::nullopt;
	};
	return ck::check(m);
}

using E = Case::Expect;
// The case table: if it cannot be built, the run cannot start either.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case kCases[] = {
    {"mm.m5", E::pass, m5<Fault::kernel>, nullptr, true},
    {"mm.m5.flaw.unit-late", E::flaw, m5<Fault::unit_late>, "free"},
    {"mm.m5.flaw.map-unlocked", E::flaw, m5<Fault::map_unlocked>, "free"},
    {"mm.m5.loan", E::pass, m5_loan<Fault::kernel>, nullptr, true},
    {"mm.m5.loan.flaw.unlocked", E::flaw, m5_loan<Fault::map_unlocked>, "free"},
    {"mm.m6", E::pass, m6<World>, nullptr, true},
    {"mm.m6.flaw.no-undo", E::flaw, m6<NoUndo>, "a refused add stayed"},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, kCases);
	} catch (...) {
		std::fputs("units: an exception ended the run\n", stderr);
		return 2;
	}
}
