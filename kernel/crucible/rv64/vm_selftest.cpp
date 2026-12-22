// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The memory self-test (LLD-02.4 §8.3 on QEMU): the threads of one domain, one on each core, map,
// fault, protect and unmap at once (uvm.S). One gives two objects the same address in turn and
// must never read the other's page; one calls the kernel with a buffer another maps and unmaps
// (LLD-02.1 §4.1); one writes code and runs it; two fill the same pages. At the end every frame
// the domain used is counted. It starts when the calls' self-test is over.
#include "kthreads.hpp"

#if KAOS_DEBUG

#include "boot.hpp"
#include "console.hpp"
#include "first.hpp"
#include "kspace.hpp"
#include "ktest_kernel.hpp"
#include "uvm_layout.h"

#include <kaos/abi/calls.h>
#include <kaos/abi/rights.h>
#include <libc-min/string.h>
#include <vm/vm.hpp>

extern "C" {
extern const char uvm_image[], uvm_remap[], uvm_copy[], uvm_toggle[], uvm_exec[], uvm_storm[],
    uvm_patch[], uvm_caller[], uvm_end[];
}

namespace kaos::crucible {
namespace {

using ull = unsigned long long;
using object::Status;
using KernelVm = core::vm::Vm<KernelPlatform>;

constexpr u32 kThreads = 9;
constexpr u64 kRemaps = 2000, kCopies = 5000, kExecs = 200, kPatches = 1000;
constexpr u64 kSecond = 1'000'000'000;

constinit object::CapTable g_table; // the kernel's side of the test
constinit u64 g_domain_handle, g_context_handle;
constinit core::object::DomainSlot* g_domain;
constinit ThreadSlot* g_threads[kThreads];
constinit u64 g_handles[kThreads], g_mine[kThreads]; // the threads', in the domain and here
constinit u64 g_self, g_storm, g_toggle, g_code;     // the kernel's objects, in the domain's table
constinit u64 g_n[7], g_missed;                      // by program: its count
constinit u32 g_bad, g_running;                      // under g_lock
constinit u32 g_lock;
constinit bool g_enough; // the copies saw both answers
constinit u64 g_since;

u64 uva(const char* label)
{
	return UVM_CODE + u64(reinterpret_cast<uptr>(label) - reinterpret_cast<uptr>(uvm_image));
}
object::ObjectHeader& named(u64 h)
{
	ObjectKernel::Pinned p;
	if (g_objects.lookup(g_table, h, 0, 0, p) != Status::ok) {
		kpanic("memory self-test: a handle", h);
	}
	return *p.obj; // the handle keeps it
}
u64 give(object::ObjectHeader& o, u32 rights)
{
	u64 h = 0;
	if (g_objects.install(g_domain->table, o, object::generation(o.state), rights, true, h) !=
	    Status::ok) {
		kpanic("memory self-test: no handle", 0);
	}
	return h;
}
u64 memory(u64 pages, u64 flags)
{
	core::vm::ObjRef r{};
	u64 h = 0;
	if (KernelVm::create(0, pages, flags, pages, core_koids(), r) != Status::ok ||
	    !KernelVm::fill_step(KernelVm::at(r)) ||
	    g_objects.install(g_domain->table, KernelVm::at(r).header, r.gen,
	                      KernelVm::rights_of(flags), false, h) != Status::ok) {
		kpanic("memory self-test: no object", pages);
	}
	return h;
}

// What the domain should have when only the last thread is left. Null: it has that.
const char* leftover()
{
	const core::object::DomainSlot& d = *g_domain;
	if (d.map_count != 0) {
		return "a mapping";
	}
	if (d.space.leaves != 2) { // the code and the support page
		return "a page";
	}
	const u64 maps = 1 + (d.map_next - 1) / core::vm::kLeafRecords + 1;
	const u64 context = 1 + (g_vlenb > kVecInlineMaxVlenb ? KernelPlatform::vec_frames() : 0);
	return KernelWorld::load(&d.frames_used, sync::Order::relaxed) ==
	               d.space.tables + d.table.leaves + 1 + maps + context
	           ? nullptr
			   : "frames";
}

// The last thread. True: the test is over.
bool finish()
{
	if (g_since == 0) {
		g_since = core_clock().now();
		for (u64 i = 0; i < UVM_E_PAGES; i++) {
			u64 v = 0;
			if (!KernelPlatform::copy_in(&v, UVM_E + i * PAGE_SIZE, 8) || v != 2) {
				g_missed++;
			}
		}
		(void)g_objects.cap_close(g_domain->table, g_storm, false);
		(void)g_objects.cap_close(g_domain->table, g_toggle, false);
		(void)g_objects.cap_close(g_domain->table, g_code, false);
		(void)g_objects.cap_close(g_domain->table, g_self, false);
		for (u32 i = 0; i < kThreads; i++) {
			(void)g_objects.cap_close(g_domain->table, g_handles[i], false);
			(void)g_objects.cap_close(g_table, g_mine[i], false);
		}
	}
	if (g_domain->map_count != 0) {
		for (const u64 at : {u64{UVM_F}, u64{UVM_G}, u64{UVM_E}}) {
			(void)KernelVm::unmap(*g_domain, at, at == UVM_E ? UVM_E_PAGES : 2, true);
		}
		return false;
	}
	const char* why = leftover();
	if (why != nullptr && core_clock().now() - g_since < 5 * kSecond) {
		return false; // what was closed is still being taken apart
	}
	why = g_bad != 0 ? "a thread" : g_missed != 0 ? "a lost page" : why;
	console::printf(
	    "KaOS vm: remaps=%llu copies=%llu/%llu execs=%llu pages=%llu patches=%llu errors=%u "
	    "lost=%llu frames=%llu%s%s selftest=%s\n",
	    ull(g_n[UVM_REMAP]), ull(g_n[UVM_COPY]), ull(g_n[UVM_TOGGLE]), ull(g_n[UVM_EXEC]),
	    ull(g_n[UVM_STORM]), ull(g_n[UVM_PATCH]), g_bad, ull(g_missed), ull(g_domain->frames_used),
	    why ? " left=" : "", why ? why : "", why ? "FAIL" : "ok");
	return true;
}

bool test_call(u32, ThreadSlot& t, Frame& f)
{
	if (frame_call_number(f) != UVM_DONE) {
		return false;
	}
	const u64 which = frame_arg(f, 0), bad = frame_arg(f, 1);
	bool last = false;
	{
		const object::TicketGuard<KernelObjectWorld> g(&g_lock, object::kRankObject);
		if (t.exit_word == 0) { // not counted yet
			if (which == UVM_COPY) {
				g_n[UVM_COPY] = frame_arg(f, 2);
				g_n[UVM_TOGGLE] = frame_arg(f, 3);
				if (bad == 0 && (g_n[UVM_COPY] == 0 || g_n[UVM_TOGGLE] == 0)) {
					return true; // until both answers were seen
				}
				g_enough = true;
			} else if (which == UVM_TOGGLE) {
				if (!g_enough && bad == 0) {
					return true;
				}
			} else {
				g_n[which] += frame_arg(f, 2);
			}
			g_bad += u32(bad);
			t.exit_word = 1; // counted; not an address, so the exit writes nothing
			g_running--;
		}
		last = g_running == 0 && which == UVM_REMAP;
	}
	if (last ? finish() : which != UVM_REMAP) {
		if (last) {
			set_test_call(nullptr);
			(void)g_objects.cap_close(g_table, g_context_handle, false);
			(void)g_objects.cap_close(g_table, g_domain_handle, false);
			object::table_release<KernelObjectWorld>(g_table);
			first_program_start();
		}
		KernelSched::exit_self(t, 0);
	}
	return true;
}

} // namespace

void vm_selftest(const boot::BootFacts& f)
{
	char v[8] = "";
	if (test_option(f, "kaos.test.vm=", v, sizeof(v)) && v[0] == 's') {
		g_n[UVM_REMAP] = 1; // the control: vm_selftest_start turns the other cores' fences off
	}
	if (object::table_init<KernelObjectWorld>(g_table) != Status::ok ||
	    KernelThreads::domain_create(0, KAOS_AUTH_MINT_EXEC, KAOS_RIGHTS_COMMON, g_table,
	                                 core_koids(), g_domain_handle) != Status::ok) {
		kpanic("memory self-test: no domain", 0);
	}
	g_domain = &core::object::domain_of(named(g_domain_handle));
	const u32 p = frame_alloc(true);
	memcpy(phys_to_virt(mem::pa_of(p)), uvm_image, uva(uvm_end) - UVM_CODE);
	KernelPhys ph;
	FrameTables al;
	if (sv::map(g_domain->space, ph, al, UVM_CODE, mem::pa_of(p), PAGE_SIZE, sv::ProtR | sv::ProtX,
	            sv::Attr::Cached, 0, false) != sv::Status::ok) {
		kpanic("memory self-test: no mapping", UVM_CODE);
	}
	kaos_sched_config cfg{};
	cfg.kind = KAOS_SCHED_TIMESHARE;
	cfg.priority = 40;
	if (KernelSched::context_create(cfg, false, 0, KAOS_RIGHTS_COMMON, g_table, core_koids(),
	                                g_context_handle) != KAOS_OK) {
		kpanic("memory self-test: no context", 0);
	}
	g_self = give(g_domain->header, KAOS_RIGHTS_COMMON);
	g_storm = memory(UVM_E_PAGES, 0);
	g_toggle = memory(8, KAOS_MEM_RESIZABLE);
	g_code = memory(2, KAOS_MEM_EXEC);
	ObjectKernel::Pinned storm;
	u64 va = 0;
	bool prefill = false;
	if (g_objects.lookup(g_domain->table, g_storm, 0, 0, storm) != Status::ok ||
	    KernelVm::map(*g_domain, storm, 0, UVM_E_PAGES, UVM_E, true,
	                  KAOS_PROT_READ | KAOS_PROT_WRITE, va, prefill) != KAOS_OK) {
		kpanic("memory self-test: no storm", 0);
	}
	storm = {};
	ObjectKernel::Pinned code;
	if (g_objects.lookup(g_domain->table, g_code, 0, 0, code) != Status::ok ||
	    KernelVm::map(*g_domain, code, 0, 2, UVM_F, true, KAOS_PROT_READ | KAOS_PROT_WRITE, va,
	                  prefill) != KAOS_OK ||
	    KernelVm::map(*g_domain, code, 0, 1, UVM_G, true, KAOS_PROT_EXEC, va, prefill) != KAOS_OK) {
		kpanic("memory self-test: no code", 0);
	}
	const u32 first[2] = {0x513, 0x8067}; // li a0, 0; ret
	memcpy(phys_to_virt(mem::pa_of(KernelVm::page_at(core::vm::memory_of(*code.obj), 0))), first,
	       sizeof first);
	code = {};
	const struct {
		const char* pc;
		u64 turns;
	} programs[kThreads] = {{uvm_storm, 0},        {uvm_storm, 0},         {uvm_copy, kCopies},
	                        {uvm_remap, kRemaps},  {uvm_toggle, 0},        {uvm_exec, kExecs},
	                        {uvm_patch, kPatches}, {uvm_caller, kPatches}, {uvm_caller, kPatches}};
	const u32 cores = u32(__builtin_popcountll(started_cores()));
	for (u32 i = 0; i < kThreads; i++) {
		u64& h = g_mine[i];
		if (KernelThreads::thread_create(*g_domain,
		                                 core::sched::context_of(named(g_context_handle)),
		                                 {.pc = uva(programs[i].pc)}, KAOS_RIGHTS_COMMON, g_table,
		                                 core_koids(), h) != Status::ok) {
			kpanic("memory self-test: no thread", i);
		}
		ThreadSlot& t = core::sched::thread_of(named(h));
		t.tflags |= core::sched::kPinned;
		t.core = u16(i % cores);
		g_handles[i] = give(t.header, KAOS_RIGHTS_COMMON);
		Frame& f0 = KernelThreads::saved(t).frame;
		frame_arg(f0, 0) = g_self;
		frame_arg(f0, 1) = g_handles[i];
		frame_arg(f0, 2) = programs[i].turns;
		frame_arg(f0, 3) = g_toggle;
		g_threads[i] = &t;
	}
	g_running = kThreads;
}

void vm_selftest_start()
{
	g_skip_fences = g_n[UVM_REMAP] != 0 ? SkipFences::ButCore0s : SkipFences::None;
	g_n[UVM_REMAP] = 0;
	set_test_call(test_call);
	for (ThreadSlot* t : g_threads) {
		(void)KernelSched::start(*t);
	}
}

} // namespace kaos::crucible

#endif
