// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel's objects: see objects.hpp.
#include "objects.hpp"

#include "console.hpp"
#include "facts/facts.hpp"
#include "facts/report.hpp"
#include "harts.hpp"
#include "ktest_kernel.hpp"
#include "object/boot_profile.hpp"
#include "object/stress.hpp"
#include "time.hpp"

#include <kaos/object/profile.hpp>
#include <span>

namespace kaos::crucible {

namespace {

using ull = unsigned long long;
using object::kArenaCount;
using object::kArenaKinds;
using object::kRules;

constinit object::ArenaDesc g_arenas[kArenaCount]{};
constinit object::ReclaimQueue g_reclaim[layout::MAX_CORES]{};
constinit u64 g_committed = 0;

static_assert(sizeof(object::KoidBlock) <= sizeof(Core::koids_));
static_assert(sizeof(object::DebugCore) <= sizeof(Core::debug_));
static_assert(layout::KVA_ARENAS + kArenaCount * object::kArenaWindow <= layout::KVA_PERCORE);

object::ProfileInput profile_input(const boot::BootFacts& f, boot::Report& report)
{
	object::ProfileInput in{};
	for (u32 i = 0; i < f.ram_count; i++) {
		in.ram_bytes += f.ram[i].size; // after the holes and the span ceiling (§4.15's G)
	}
	in.devices = f.device_nodes;
	in.cores = f.cores;
	const auto bad = [&](kstd::StrView w) {
		char text[40];
		u32 n = 0;
		for (char c : w) {
			if (n + 1 < sizeof(text)) {
				text[n++] = c;
			}
		}
		text[n] = '\0';
		report.add(boot::ReportKind::OptionIgnored, boot::Severity::Degraded, 0, 0, 0, "%s", text);
	};
	fdt::Blob blob;
	const std::span<const u8> dtb(static_cast<const u8*>(phys_to_virt(f.dtb_copy_pa)), f.dtb_size);
	if (fdt::Blob::open(dtb, blob) == fdt::Error::Ok) {
		core::object::read_chosen_overrides(blob, in, bad);
	}
	core::object::read_cmdline_overrides(kstd::StrView(f.cmdline, f.cmdline_len), in, bad);
	return in;
}

} // namespace

constinit ObjectKernel g_objects{};
constinit u64 KernelObjectWorld::g_pin_limit = 0;

u64 objects_committed()
{
	return g_committed;
}

void objects_init(const boot::BootFacts& f, boot::Report& report)
{
	const object::ProfileInput in = profile_input(f, report);
	const object::Profile p = object::profile(in);
	if (const object::CheckResult r = object::check_profile(in, p);
	    r.check != object::ProfileCheck::ok) {
		const int s = object::arena_slot(r.kind);
		console::printf("arena profile: %s %s committed %llu of %llu RAM bytes\n",
		                object::profile_check_name(r.check), s < 0 ? "" : kRules[s].name,
		                ull(p.committed), ull(in.ram_bytes));
		kpanic(object::profile_check_name(r.check), p.committed);
	}
	KernelObjectWorld::g_pin_limit = 0xFFFF - p.pin_headroom;
	for (u32 i = 0; i < kArenaCount; i++) {
		const u64 bytes = (p.capacity[i] * p.slot_bytes[i] + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
		object::ArenaDesc& a = g_arenas[i];
		a.kind = u8(kArenaKinds[i]);
		a.slot_bytes = p.slot_bytes[i];
		a.capacity = u32(p.capacity[i]);
		a.base = layout::KVA_ARENAS + i * object::kArenaWindow;
		kmap_fresh(a.base, bytes);
		g_committed += bytes;
		g_objects.arenas[a.kind] = &a;
		report.add(boot::ReportKind::Arena, boot::Severity::Info, a.kind, a.capacity, bytes,
		           "arena %s", kRules[i].name);
	}
	g_objects.reclaim = g_reclaim;
	g_objects.cores = f.cores;
	report.add(boot::ReportKind::Objects, boot::Severity::Info, 0, g_committed, p.pin_headroom,
	           "arenas %llu KiB", ull(g_committed >> 10));
	console::printf(
	    "KaOS arenas: G=%llu D=%u threads=%u memory=%u committed=%llu KiB\n", ull(p.gib),
	    in.devices, u32(p.capacity[object::arena_slot(object::Kind::thread)]),
	    u32(p.capacity[object::arena_slot(object::Kind::memory)]), ull(g_committed >> 10));
}

#if KAOS_DEBUG

[[noreturn]] void KernelWorld::debug_failed(const char* what, const object::ObjectHeader* o)
{
	const object::DebugCore& d = debug_core();
	console::printf("object check on core %llu: %s; pins held %u, locks held %u\n",
	                ull(this_core().index), what, d.pins_held, d.locks_held);
	const auto name = [](const char* text, const object::ObjectHeader& h) {
		console::printf("%s %s index %u koid %llu\n", text,
		                kRules[object::arena_slot(object::Kind(object::meta_kind(h.meta)))].name,
		                g_objects.index_of(h), ull(h.koid));
	};
	if (o != nullptr) {
		name("  object:", *o);
	}
	for (const object::DebugCore::Pin& p : d.step) {
		if (p.object != 0) {
			name("  pinned:", *reinterpret_cast<const object::ObjectHeader*>(p.object));
		}
	}
	kpanic(what, this_core().index);
}

namespace {

using Stress = core::object::Stress<KernelObjectWorld>;
constinit Stress g_stress{g_objects};
constinit core::object::StressCore g_stress_core[layout::MAX_CORES]{};
constinit u64 g_stress_end = 0;

void stress_core(u32 core)
{
	core::object::StressCore& c = g_stress_core[core];
	c.koids = &core_koids();
	// At least 100 rounds, so that every arena's reuse delay (64 slots) is passed.
	for (u32 r = 0; r < 100 || time_now() < g_stress_end; r++) {
		g_stress.round(core, c);
	}
}

// The debug checks' controls: `kaos.test.objects=pin-crosses|pins|rank` breaks one rule.
void break_a_rule(const char* rule)
{
	object::CapTable t;
	u64 h = 0;
	const auto init = [](object::ObjectHeader&) {};
	if (object::table_init<KernelObjectWorld>(t) != object::Status::ok ||
	    g_objects.create(u8(object::Kind::memory), 0, init, object::kRightDestroy, t, core_koids(),
	                     h) != object::Status::ok) {
		kpanic("self-test object", 0);
	}
	ObjectKernel::Pinned pins[object::kP + 1];
	if (rule[0] == 'r') { // the table lock under a leaf
		KernelWorld::lock(&g_arenas[0].lock);
		KernelWorld::lock(&t.lock, object::kRankTable);
		return;
	}
	const u32 n = rule[3] == 's' ? object::kP + 1 : 1;
	for (u32 i = 0; i < n; i++) {
		(void)g_objects.lookup(t, h, 0, 0, pins[i]);
	}
	object::step_end<KernelObjectWorld>();
}

} // namespace

void objects_selftest(const boot::BootFacts& f)
{
	char rule[16] = "";
	if (test_option(f, "kaos.test.objects=", rule, sizeof(rule))) {
		break_a_rule(rule);
	}
	if (!g_stress.begin()) {
		kpanic("object self-test: no table", 0);
	}
	g_stress_end = time_now() + f.timebase_hz / 5;
	const u32 cores = on_each_core(stress_core);
	g_stress.end(g_stress_core[0]);

	u64 creates = 0, pins = 0, gone = 0, steps = 0, ended = 0;
	const char* failed = nullptr;
	for (u32 i = 0; i < f.cores; i++) {
		const core::object::StressCore& c = g_stress_core[i];
		creates += c.creates;
		pins += c.pins;
		gone += c.gone;
		ended += c.ended_pinned;
		steps += c.reclaim_steps;
		if (c.failed != nullptr && failed == nullptr) {
			failed = c.failed;
			console::printf("object self-test: core %u: %s (%s)\n", i, c.failed,
			                kRules[object::arena_slot(object::Kind(c.failed_kind))].name);
		}
	}
	u32 max_pins = 0;
	bool reused = true;
	for (u32 i = 0; i < kArenaCount; i++) {
		const object::ArenaDesc& a = g_arenas[i];
		u32 most = 0;
		for (u32 s = 1; s < a.hwm; s++) {
			const u32 n = object::arena_header(a, s)->meta >> 16;
			most = n > most ? n : most;
		}
		max_pins = most > max_pins ? most : max_pins;
		reused = reused && a.hwm - 1 < creates / kArenaCount;
		console::printf("  arena %s: %u of %u slots used, retired %u, max_pins %u\n",
		                kRules[i].name, a.hwm - 1, a.capacity, a.retired, most);
	}
	const bool ok = failed == nullptr && reused;
	console::printf("KaOS objects: cores=%u kinds=%u creates=%llu pins=%llu gone=%llu "
	                "ended-pinned=%llu reclaim=%llu max_pins=%u selftest=%s\n",
	                cores, kArenaCount, ull(creates), ull(pins), ull(gone), ull(ended), ull(steps),
	                max_pins, ok ? "ok" : "FAIL");
	if (!ok) {
		kpanic(failed ? failed : "no slot was reused", 0);
	}
}

#endif

} // namespace kaos::crucible
