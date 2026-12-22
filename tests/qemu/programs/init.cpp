// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The first program of the QEMU tests: checks what the kernel started it with (LLD-02.1 §4.8,
// §8 "Start"), reads the boot image as init would (LLD-01.7 §4.3-§4.6), and tries the cache
// instructions the support page allows and the ones it does not (LLD-01.3 §8.6). It prints a
// line for each thing that is wrong, then `init: ... selftest=ok`.
#include "p1.hpp"

#include <kaos/abi/kinds.h>
#include <kaos/abi/report.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>
#include <kaos/abi/version.h>
#include <kaos/bootfs/bootfs.hpp>
#include <kaos/bootfs/elf.hpp>
#include <libc-min/string.h>

using namespace p1;
namespace bootfs = kaos::bootfs;

extern "C" {
u64 __stack_chk_guard = 0x5ca1ab1e5ca1ab1e;
[[noreturn]] void __stack_chk_fail()
{
	Line() << "init: stack smashed selftest=FAIL";
	exit(1);
}
void _start();
void try_clean();
void try_flush();
void try_inval();
void try_zero();
void try_store();
void try_load();
void try_jump();
u64 leaf(u64);
}

namespace {

static_assert(KAOS_SYS_THREAD_EXIT == 12); // start.S
constexpr u64 kPage = KAOS_PAGE_SIZE;
constexpr u32 kReadRights = u32{KAOS_RIGHT_GRANT} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_MAP_READ;

const kaos_start_info* g_start;
const kaos_support_page* g_support;
u32 g_bad;
u64 g_data = 0x0123'4567'89AB'CDEF; // in the file
u64 g_bss[3 * kPage / 8];           // not

void check(bool ok, const char* what)
{
	if (!ok) {
		g_bad++;
		Line() << "init: wrong: " << what;
	}
}

u64 map(kaos_handle_t memory, u64 first, u64 pages, u32 prot)
{
	const kaos_sysret r = call(KAOS_SYS_VM_MAP, g_start->domain, memory, first, pages, 0, prot);
	return r.status == KAOS_OK ? r.r1 : 0;
}
template <class T> const T* view(kaos_handle_t memory, u64 pages)
{
	const u64 va = map(memory, 0, pages, KAOS_PROT_READ);
	if (va == 0) {
		Line() << "init: a start handle cannot be mapped selftest=FAIL";
		exit(1);
	}
	return reinterpret_cast<const T*>(va);
}
// Does a thread that runs `body(a0)` get past it?
bool survives(void (*body)(), u64 a0)
{
	kaos_thread_args args{};
	args.sched = g_start->sched;
	args.pc = reinterpret_cast<u64>(body);
	args.arg0 = a0;
	const kaos_sysret t =
	    call(KAOS_SYS_THREAD_CREATE, g_start->domain, reinterpret_cast<u64>(&args));
	kaos_thread_info info{};
	bool ok = t.status == KAOS_OK && call(KAOS_SYS_THREAD_START, t.r1).status == KAOS_OK;
	while (ok && info.state != KAOS_THREAD_EXITED) {
		(void)call(KAOS_SYS_SCHED, KAOS_SCHED_OP_YIELD);
		ok = call(KAOS_SYS_THREAD_INFO, t.r1, reinterpret_cast<u64>(&info)).status == KAOS_OK;
	}
	check(ok && (info.exit_code == 1 || info.exit_code == -1), "a thread");
	(void)call(KAOS_SYS_CAP_CLOSE, t.r1);
	return info.exit_code == 1;
}

// ---- LLD-02.1 §4.8 ----------------------------------------------------------------------------

u64 handle(kaos_handle_t h, u32 kind, u32 rights, const char* what)
{
	kaos_cap_info i{};
	const bool ok = call(KAOS_SYS_CAP_INFO, h, reinterpret_cast<u64>(&i)).status == KAOS_OK;
	check(ok && i.kind == kind && i.rights == rights, what);
	return i.aux0;
}

void check_start(u64 others)
{
	const kaos_start_info& s = *g_start;
	check(others == 0, "a register is not zero");
	check(s.magic == KAOS_START_MAGIC && s.abi_version == KAOS_ABI_VERSION, "the start page");
	check(g_support->magic == KAOS_SUPPORT_MAGIC && g_support->abi_version == KAOS_ABI_VERSION &&
	          g_support->support_page_va == reinterpret_cast<u64>(g_support),
	      "the support page");
	handle(s.domain, KAOS_KIND_DOMAIN, u32{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_KILL, "domain");
	handle(s.thread, KAOS_KIND_THREAD, u32{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_START, "thread");
	handle(s.sched, KAOS_KIND_SCHED_CONTEXT,
	       u32{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_BIND | KAOS_RIGHT_CONFIGURE, "sched");
	handle(s.bootfs, KAOS_KIND_MEMORY, kReadRights | KAOS_RIGHT_MAP_EXEC, "bootfs");
	handle(s.devicetree, KAOS_KIND_MEMORY, kReadRights, "devicetree");
	handle(s.platform_report, KAOS_KIND_MEMORY, kReadRights, "platform_report");
	handle(s.entropy, KAOS_KIND_MEMORY, kReadRights | KAOS_RIGHT_MAP_WRITE, "entropy");
	check(s.log_ring == 0 && s.pressure == 0 && s.bootfs_address == 0 && s.reserved[0] == 0 &&
	          s.reserved[1] == 0,
	      "a field that should be zero");

	kaos_domain_info d{};
	check(call(KAOS_SYS_DOMAIN_INFO, s.domain, reinterpret_cast<u64>(&d)).status == KAOS_OK &&
	          d.live_threads == 1 &&
	          d.authorities == (u32{KAOS_AUTH_LOG} | KAOS_AUTH_HARDWARE | KAOS_AUTH_MINT_EXEC |
	                            KAOS_AUTH_REALTIME),
	      "the domain");
	kaos_thread_info t{};
	check(call(KAOS_SYS_THREAD_INFO, s.thread, reinterpret_cast<u64>(&t)).status == KAOS_OK &&
	          t.priority == KAOS_INIT_PRIORITY && memcmp(t.name, "init", 5) == 0,
	      "the thread");

	check(g_data == 0x0123'4567'89AB'CDEF, "the data segment");
	for (const u64 v : g_bss) {
		check(v == 0, "the zeroed segment");
	}
	g_data = 0;
	const u64 here = reinterpret_cast<u64>(__builtin_frame_address(0));
	check(here > s.stack_base && here < s.stack_base + s.stack_size &&
	          s.stack_size == KAOS_INIT_STACK_SIZE,
	      "the stack");
	auto* low = reinterpret_cast<volatile u64*>(s.stack_base);
	*low = 7;
	auto* msg = reinterpret_cast<volatile u64*>(s.msg_page);
	check(*low == 7 && *msg == 0, "the stack's end or the message page");
	*msg = 7;
	check(!survives(try_load, s.stack_base - 8), "no gap below the stack");
	check(!survives(try_load, s.stack_base + s.stack_size), "no gap above the stack");
	check(!survives(try_store, reinterpret_cast<u64>(g_start)), "the start page is writable");
	check(!survives(try_store, reinterpret_cast<u64>(&leaf)), "the text is writable");
	check(!survives(try_jump, s.stack_base), "the stack is executable");
}

void check_memories()
{
	const auto* tree = view<u8>(g_start->devicetree, 1);
	check(tree[0] == 0xD0 && tree[1] == 0x0D && tree[2] == 0xFE && tree[3] == 0xED,
	      "the devicetree");

	// The seed: taken, and overwritten.
	const u64 at = map(g_start->entropy, 0, 1, u32{KAOS_PROT_READ} | KAOS_PROT_WRITE);
	check(at != 0, "the entropy page's mapping");
	if (at != 0) {
		auto& e = *reinterpret_cast<kaos_entropy_page*>(at);
		u32 zeros = 0;
		for (u32 i = 0; i < e.length && i < KAOS_ENTROPY_SEED_MAX; i++) {
			zeros += e.seed[i] == 0 ? 1 : 0;
		}
		check(e.magic == KAOS_ENTROPY_MAGIC && e.length == 64 && zeros < 16 &&
		          e.credited == g_support->entropy_credited &&
		          (e.sources & KAOS_ENTROPY_JITTER) != 0,
		      "the entropy page");
		memset(&e, 0, sizeof(e));
	}
}

// ---- LLD-01.3 §8.6 ----------------------------------------------------------------------------

const char* yes(bool b)
{
	return b ? "yes" : "no";
}

// The report, the support page and the instructions must say the same.
void check_cache()
{
	const auto* h = view<kaos_report_header>(g_start->platform_report, KAOS_REPORT_PAGES);
	const auto* entries = reinterpret_cast<const kaos_report_entry*>(h + 1);
	check(h->magic == KAOS_REPORT_MAGIC && h->version == KAOS_REPORT_VERSION &&
	          h->entry_count != 0 && h->entry_count <= KAOS_REPORT_MAX_ENTRIES &&
	          h->cores_started == g_support->cores_online &&
	          h->credited_entropy == g_support->entropy_credited,
	      "the platform report");
	bool zicbom = true, svpbmt = true, entropy = false;
	for (u32 i = 0; i < h->entry_count && i < KAOS_REPORT_MAX_ENTRIES; i++) {
		const kaos_report_entry& e = entries[i];
		if (e.kind == KAOS_REPORT_EXT_ABSENT) {
			zicbom = zicbom && memcmp(e.text, "no Zicbom", 9) != 0;
			svpbmt = svpbmt && memcmp(e.text, "no Svpbmt", 9) != 0;
		}
		entropy = entropy || e.kind == KAOS_REPORT_ENTROPY;
	}
	const kaos_support_page& p = *g_support;
	check(entropy, "no ENTROPY entry");
	check(zicbom == (p.cbom_block_size != 0), "Zicbom: the report and the support page");
	check(svpbmt == ((p.platform_flags & KAOS_PLAT_SVPBMT) != 0),
	      "Svpbmt: the report and the support page");
	const u64 line = reinterpret_cast<u64>(g_bss);
	const bool clean = survives(try_clean, line), flush = survives(try_flush, line),
	           inval = survives(try_inval, line);
	const u64 zeroed = (line + kPage - 1) & ~(kPage - 1); // cbo.zero clears a whole block
	auto* word = reinterpret_cast<volatile u64*>(zeroed);
	*word = 7;
	const bool zero = survives(try_zero, zeroed);
	check(clean == ((p.user_cbo & KAOS_USER_CBO_CLEAN) != 0), "cbo.clean and user_cbo");
	check(flush == ((p.user_cbo & KAOS_USER_CBO_FLUSH) != 0), "cbo.flush and user_cbo");
	check(zero == ((p.user_cbo & KAOS_USER_CBO_ZERO) != 0) && *word == (zero ? 0 : 7),
	      "cbo.zero and user_cbo");
	check(!inval && (p.user_cbo & KAOS_USER_CBO_INVAL) == 0, "cbo.inval did not fault");
	Line() << "init: cbom=" << p.cbom_block_size << " cboz=" << p.cboz_block_size
	       << " svpbmt=" << yes(svpbmt) << " clean=" << yes(clean) << " zero=" << yes(zero)
	       << " inval=" << yes(inval);
}

// ---- LLD-01.7 §4.3-§4.6 -----------------------------------------------------------------------

// This program's file again, as a slice of the image: the same bytes, and they run.
void check_slice(const bootfs::Bootfs& fs, u32 index)
{
	const bootfs::Entry e = fs.entry(index);
	const u64 pages = bootfs::round_up_page(e.size) / kPage;
	const u32 rights = u32{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_MAP_EXEC | KAOS_RIGHT_INSPECT;
	const kaos_sysret s = call(KAOS_SYS_MEM, KAOS_MEM_OP_SLICE, g_start->bootfs,
	                           e.data_offset / kPage, pages, rights);
	check(s.status == KAOS_OK, "no slice");
	const u64 base = map(s.r1, 0, pages, u32{KAOS_PROT_READ} | KAOS_PROT_EXEC);
	(void)call(KAOS_SYS_CAP_CLOSE, s.r1); // the mapping keeps it
	bootfs::LoadPlan plan;
	if (base == 0 || bootfs::load_plan({reinterpret_cast<const u8*>(base), e.size}, plan) !=
	                     bootfs::ElfError::Ok) {
		check(false, "the slice's program");
		return;
	}
	check(plan.entry == reinterpret_cast<u64>(&_start), "the slice's entry");
	const u64 mine = reinterpret_cast<u64>(&leaf);
	bool ran = false;
	for (u32 i = 0; i < plan.count; i++) {
		const bootfs::Segment& g = plan.segments[i];
		if (!g.write) {
			check(memcmp(reinterpret_cast<const void*>(g.va),
			             reinterpret_cast<const void*>(base + g.offset), g.file_size) == 0,
			      "a segment is not the file's");
		}
		if (g.exec && mine >= g.va && mine - g.va < g.file_size) {
			const u64 there = base + g.offset + (mine - g.va);
			ran = reinterpret_cast<u64 (*)(u64)>(there)(5) == there + 5;
		}
	}
	check(ran, "the slice does not run");
}

u32 check_image(u32& refused)
{
	const u64 pages =
	    handle(g_start->bootfs, KAOS_KIND_MEMORY, kReadRights | KAOS_RIGHT_MAP_EXEC, "bootfs");
	check(call(KAOS_SYS_VM_MAP, g_start->domain, g_start->bootfs, 0, 1, 0,
	           u32{KAOS_PROT_READ} | KAOS_PROT_WRITE)
	              .status == KAOS_NO_RIGHTS,
	      "the image can be mapped for writing");
	const bootfs::Bytes image(view<u8>(g_start->bootfs, pages), pages * kPage);
	bootfs::Bootfs fs;
	u32 where = 0;
	if (const auto e = bootfs::Bootfs::open(image, fs, &where); e != bootfs::BootfsError::Ok) {
		Line() << "init: the image's entry " << where << ": " << bootfs::error_name(e);
		g_bad++;
		return 0;
	}
	for (u32 i = 0; i < fs.count(); i++) {
		if (!fs.digest_ok(i)) {
			refused++;
			Line() << "init: refused " << fs.name(i) << ": "
			       << bootfs::error_name(bootfs::BootfsError::BadDigest);
		}
	}
	const auto me = fs.find("system/init");
	const auto hello = fs.find("system/boot/hello");
	check(me.has_value() && hello.has_value(), "a file is missing");
	if (me.has_value()) {
		check_slice(fs, *me);
	}
	return fs.count();
}

} // namespace

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 others)
{
	g_start = start;
	g_support = support;
	check_start(others);
	check_memories();
	check_cache();
	u32 refused = 0;
	const u32 files = check_image(refused);
	Line() << "init: files=" << files << " refused=" << refused
	       << " credited=" << support->entropy_credited
	       << " selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	exit(g_bad);
}
