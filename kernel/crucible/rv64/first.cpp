// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The first program: see first.hpp. Its segments that are not writable are the image's own
// pages; a writable one is copied into fresh memory. At the top of the window, going down: the
// start page, the message page, a gap, the stack, and nothing below that.
#include "first.hpp"

#include "bootimage.hpp"
#include "console.hpp"
#include "entropy.hpp"
#include "facts/report.hpp"
#include "kspace.hpp"
#include "ktest_kernel.hpp"
#include "kthreads.hpp"
#include "panic.hpp"

#include <kaos/abi/calls.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/ring.h>
#include <kaos/abi/start.h>
#include <kaos/abi/version.h>
#include <libc-min/string.h>
#include <vm/vm.hpp>

#if KAOS_TRAP_FLAWS
extern "C" kaos::crucible::u32 g_trap_flaw;
#endif

namespace kaos::crucible {
namespace {

using object::Status;
using KernelVm = core::vm::Vm<KernelPlatform>;
using core::vm::ObjRef;
using ull = unsigned long long;

constexpr u32 kDomainRights = uint32_t{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_KILL;
constexpr u32 kThreadRights = uint32_t{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_START;
constexpr u32 kContextRights =
    uint32_t{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_BIND | KAOS_RIGHT_CONFIGURE;
constexpr u32 kReadRights = uint32_t{KAOS_RIGHT_GRANT} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_MAP_READ;
constexpr u64 kStackPages = KAOS_INIT_STACK_SIZE / PAGE_SIZE;

constinit object::CapTable g_table; // the kernel's: the program's Domain, for good (LLD-02.3 §4.4)
constinit ThreadSlot* g_thread = nullptr;
constinit u64 g_koid = 0; // the first program's domain; 0: there is none

void must(Status s, const char* what)
{
	if (s != Status::ok) {
		kpanic(what, u64(s));
	}
}
object::ObjectHeader& named(object::CapTable& t, u64 h)
{
	ObjectKernel::Pinned p;
	must(g_objects.lookup(t, h, 0, 0, p), "first program: a handle");
	return *p.obj; // the handle keeps it
}

// A memory object on its way into the program: it has the maker's reference until `drop`.
struct Made {
	ObjRef ref{};
	core::vm::MemorySlot& slot() const { return KernelVm::at(ref); }
	void* page(u64 n) const
	{
		const u32 p = KernelVm::make_page(slot(), n);
		if (p == 0) {
			kpanic("first program: no memory", n);
		}
		return phys_to_virt(mem::pa_of(p));
	}
	void drop() const { KernelVm::abandon(ref); }
};
Made fresh(u64 pages, u32 owner, u64 flags = 0)
{
	Made m;
	must(KernelVm::create(owner, pages, flags, pages, core_koids(), m.ref),
	     "first program: no object");
	return m;
}
u64 give(core::object::DomainSlot& d, const Made& m, u32 rights)
{
	u64 h = 0;
	must(g_objects.install(d.table, m.slot().header, m.ref.gen, rights, true, h),
	     "first program: no handle");
	return h;
}

void map(core::object::DomainSlot& d, const Made& m, u64 first, u64 pages, u64 va, u8 prot)
{
	const u32 rights = u32{KAOS_RIGHT_MAP_READ} |
	                   ((prot & KAOS_PROT_WRITE) != 0 ? u32{KAOS_RIGHT_MAP_WRITE} : 0) |
	                   ((prot & KAOS_PROT_EXEC) != 0 ? u32{KAOS_RIGHT_MAP_EXEC} : 0);
	u64 h = 0;
	must(g_objects.install(g_table, m.slot().header, m.ref.gen, rights, true, h),
	     "first program: no handle");
	{
		ObjectKernel::Pinned p;
		must(g_objects.lookup(g_table, h, 0, 0, p), "first program: a handle");
		bool prefill = false;
		u64 at = va;
		u32 s = KernelVm::map(d, p, first, pages, va, true, prot, at, prefill);
		while (prefill && (s == KAOS_OK || s == core::vm::kAgain)) {
			s = KernelVm::map_fill(d, p, at, va + pages * PAGE_SIZE);
			if (s == KAOS_OK) {
				break;
			}
		}
		if (s != KAOS_OK) { // a segment where the stack goes, or no memory
			console::printf("KaOS init: cannot map 0x%llx\n", ull(va));
			kpanic("INIT_INVALID", s);
		}
	}
	must(g_objects.cap_close(g_table, h, false), "first program: a handle");
}

struct Loaded {
	u64 shared = 0, copied = 0; // pages
};
void load(core::object::DomainSlot& d, const BootImage& image, Loaded& n)
{
	const Made whole{image.memory};
	for (u32 i = 0; i < image.plan.count; i++) {
		const bootfs::Segment& s = image.plan.segments[i];
		const u64 in_page = s.va % PAGE_SIZE, va = s.va - in_page;
		const u64 pages = (in_page + s.mem_size + PAGE_SIZE - 1) / PAGE_SIZE;
		const u64 first = image.program_page + s.offset / PAGE_SIZE;
		if (!s.write) {
			map(d, whole, first, pages, va,
			    s.exec ? u32{KAOS_PROT_READ} | KAOS_PROT_EXEC : u32{KAOS_PROT_READ});
			n.shared += pages;
			continue;
		}
		const Made m = fresh(pages, d.space.domain);
		const u64 end = in_page + s.file_size;
		for (u64 at = in_page; at < end;) { // the rest is zero
			const u64 page = at / PAGE_SIZE, off = at % PAGE_SIZE;
			const u64 left = PAGE_SIZE - off, len = end - at < left ? end - at : left;
			const auto* from = static_cast<const u8*>(
			    phys_to_virt(mem::pa_of(KernelVm::page_at(whole.slot(), first + page))));
			memcpy(static_cast<u8*>(m.page(page)) + off, from + off, len);
			at += len;
			n.copied++;
		}
		map(d, m, 0, pages, va, u32{KAOS_PROT_READ} | KAOS_PROT_WRITE);
		m.drop();
	}
}

// Is the entry point's page the image's own?
bool in_place(core::object::DomainSlot& d, const BootImage& image)
{
	KernelPhys ph;
	const auto t = sv::translate(d.space, ph, image.plan.entry);
	const u64 page = t.pa / PAGE_SIZE;
	for (u32 i = 0; t.ok && i < image.plan.count; i++) {
		const bootfs::Segment& s = image.plan.segments[i];
		if (s.exec && image.plan.entry >= s.va && image.plan.entry - s.va < s.mem_size) {
			const u64 n = (image.plan.entry - s.va + s.offset) / PAGE_SIZE;
			return KernelVm::page_at(KernelVm::at(image.memory), image.program_page + n) == page;
		}
	}
	return false;
}

// Boot memory (Pool::Kernel), which has no list to go back to (LLD-02.4 §2.3): not dropped either.
Made devicetree(const boot::BootFacts& f)
{
	Made m;
	must(KernelVm::create_of((f.dtb_size + PAGE_SIZE - 1) / PAGE_SIZE, core_koids(),
	                         [&](u64 page) { return u32(mem::pfn_of(f.dtb_copy_pa) + page); },
	                         m.ref),
	     "first program: no devicetree");
	return m;
}
// The kernel goes on writing it, so it is not dropped: it outlives its readers (LLD-02.7 §4.10).
Made log_memory(u64 pa)
{
	Made m;
	must(KernelVm::create_of(
	         KAOS_LOG_PAGES, core_koids(), [&](u64 page) { return u32(mem::pfn_of(pa) + page); },
	         m.ref),
	     "first program: no log");
	return m;
}
Made report_memory(const boot::Report& report)
{
	Made m;
	const auto* pages = reinterpret_cast<const u8*>(&report.pages());
	must(KernelVm::create_of(
	         KAOS_REPORT_PAGES, core_koids(),
	         [&](u64 page) {
		         const u32 p = frame_alloc(false);
		         if (p == 0) {
			         kpanic("first program: no memory", page);
		         }
		         memcpy(phys_to_virt(mem::pa_of(p)), pages + page * PAGE_SIZE, PAGE_SIZE);
		         return p;
	         },
	         m.ref),
	     "first program: no report");
	return m;
}

} // namespace

void first_program_prepare(const boot::BootFacts& f, boot::Report& report, u64 log_pa)
{
	report.freeze({.boot_ns = core_clock().now(),
	               .vm_mode = u8(g_vm_mode == VmMode::Sv48 ? 48 : 39),
	               .intc = u8(f.intc.kind),
	               .credited_entropy = u8(entropy().credited >= kCreditedSeed ? 1 : 0),
	               .cores_started = u32(__builtin_popcountll(started_cores())),
	               .harts_seen = f.hart_count});
	const BootImage& image = boot_image();
	if (image.pages == 0 || image.found != bootfs::BootfsError::Ok ||
	    image.loadable != bootfs::ElfError::Ok) {
		return;
	}
	u64 mine = 0;
	must(object::table_init<KernelObjectWorld>(g_table), "first program: no table");
	must(KernelThreads::domain_create(
	         0, u32{KAOS_AUTH_LOG} | KAOS_AUTH_HARDWARE | KAOS_AUTH_MINT_EXEC | KAOS_AUTH_REALTIME,
	         kDomainRights, g_table, core_koids(), mine),
	     "first program: no domain");
	core::object::DomainSlot& d = core::object::domain_of(named(g_table, mine));
	g_koid = d.header.koid;
	Loaded pages;
	load(d, image, pages);

	const u64 start_va = KernelVm::window_end(d) - PAGE_SIZE, msg_va = start_va - PAGE_SIZE;
	const u64 stack_top = msg_va - PAGE_SIZE, stack_va = stack_top - KAOS_INIT_STACK_SIZE;
	const u32 me = d.space.domain;
	const Made stack = fresh(kStackPages, me), msg = fresh(1, me, KAOS_MEM_EAGER),
	           start = fresh(1, me);
	mem::Pfn msg_frame = mem::kNoPfn; // the thread's own hold of the page
	(void)msg.page(0);
	if (KernelVm::hold_page(msg.slot(), 0, msg_frame) != KAOS_OK) {
		kpanic("first program: no message page", 0);
	}
	map(d, stack, 0, kStackPages, stack_va, u32{KAOS_PROT_READ} | KAOS_PROT_WRITE);
	map(d, msg, 0, 1, msg_va, u32{KAOS_PROT_READ} | KAOS_PROT_WRITE);
	map(d, start, 0, 1, start_va, KAOS_PROT_READ);

	auto& info = *static_cast<kaos_start_info*>(start.page(0));
	info.magic = KAOS_START_MAGIC;
	info.abi_version = KAOS_ABI_VERSION;
	info.msg_page = msg_va;
	info.stack_base = stack_va;
	info.stack_size = KAOS_INIT_STACK_SIZE;
	must(g_objects.install(d.table, d.header, object::generation(d.header.state), kDomainRights,
	                       true, info.domain),
	     "first program: no handle");
	kaos_sched_config cfg{};
	cfg.kind = KAOS_SCHED_FIXED;
	cfg.priority = KAOS_INIT_PRIORITY;
	if (const u32 s = KernelSched::context_create(cfg, false, me, kContextRights, d.table,
	                                              core_koids(), info.sched);
	    s != KAOS_OK) {
		kpanic("first program: no context", s);
	}
	const char name[KAOS_THREAD_NAME_MAX] = "init";
	must(KernelThreads::thread_create(d, core::sched::context_of(named(d.table, info.sched)),
	                                  {.pc = image.plan.entry,
	                                   .sp = stack_top,
	                                   .arg0 = start_va,
	                                   .arg1 = layout::support_page(g_vm_mode),
	                                   .name = name,
	                                   .msg_pfn = msg_frame},
	                                  kThreadRights, d.table, info.thread),
	     "first program: no thread");

	const Made tree = devicetree(f), facts = report_memory(report), seed = fresh(1, 0);
	entropy_hand_over(*static_cast<kaos_entropy_page*>(seed.page(0)));
	u32 image_rights = kReadRights | KAOS_RIGHT_MAP_EXEC;
#if KAOS_TRAP_FLAWS
	char v[4] = "";
	if (test_option(f, "kaos.test.first=", v, sizeof(v))) {
		image_rights |= KAOS_RIGHT_MAP_WRITE; // the control: the program must notice
	}
	if (test_option(f, "kaos.test.reap=", v, sizeof(v))) {
		g_trap_flaw = 12;
	}
	if (test_option(f, "kaos.test.restart=", v, sizeof(v))) {
		g_trap_flaw = 13;
	}
	if (test_option(f, "kaos.test.starve=", v, sizeof(v))) {
		g_trap_flaw = 14;
	}
	if (test_option(f, "kaos.test.ended=", v, sizeof(v))) {
		g_trap_flaw = 15;
	}
	if (test_option(f, "kaos.test.short=", v, sizeof(v))) {
		g_trap_flaw = 2; // so must this one: a call's return leaves s1 as the kernel had it
	}
#endif
	info.bootfs = give(d, Made{image.memory}, image_rights);
	info.devicetree = give(d, tree, kReadRights);
	info.platform_report = give(d, facts, kReadRights);
	info.log_ring = give(d, log_memory(log_pa), kReadRights); // its maker's reference stays
	info.entropy = give(d, seed, kReadRights | KAOS_RIGHT_MAP_WRITE);
	for (const Made& m : {stack, msg, start, facts, seed, Made{image.memory}}) {
		m.drop();
	}
#if KAOS_DEBUG
	char fence[8] = "";
	if (test_option(f, "kaos.test.fence=", fence, sizeof(fence)) && fence[0] == 's') {
		g_skip_fences =
		    SkipFences::Answers; // tlb_stress's control: the other cores keep what they have
	}
	char sync[8] = "";
	g_sync_ignored = test_option(f, "kaos.test.sync=", sync, sizeof(sync)) && sync[0] == 'n';
#endif
	g_thread = &core::sched::thread_of(named(d.table, info.thread));
	console::printf("KaOS init: entry 0x%llx, %llu pages of the image, %llu copied, text %s\n",
	                ull(image.plan.entry), ull(pages.shared), ull(pages.copied),
	                in_place(d, image) ? "in place" : "ELSEWHERE");
}

void first_program_start()
{
	const BootImage& image = boot_image();
	if (image.pages == 0) {
#if KAOS_DEBUG
		console::printf("KaOS init: no boot image\n");
		return;
#else
		kpanic("NO_BOOT_IMAGE", 0);
#endif
	}
	if (image.found == bootfs::BootfsError::NoInit) {
		kpanic("NO_INIT", 0);
	}
	if (g_thread == nullptr) {
		const bool entry = image.found != bootfs::BootfsError::Ok;
		console::printf("KaOS init: INIT_INVALID %s\n", entry ? bootfs::error_name(image.found)
		                                                      : bootfs::error_name(image.loadable));
		kpanic("INIT_INVALID", entry ? u64(image.found) : u64(image.loadable));
	}
	(void)KernelSched::start(*g_thread);
}

void first_program_reaped(const core::object::DomainSlot& d)
{
	if (d.header.koid != g_koid) {
		return;
	}
#if KAOS_TRAP_FLAWS
	if (g_trap_flaw == 15) { // init.ended's control
		return;
	}
#endif
	panic(PanicReason::InitEnded, {}, nullptr, "init has ended with code %lld",
	      static_cast<long long>(d.exit_code));
}

} // namespace kaos::crucible
