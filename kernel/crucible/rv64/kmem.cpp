// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Boot memory (LLD-01.1 §4.6 steps 4-9): see kmem.hpp.
//
// THE BOOT WINDOW. The direct map's own tables, and the first frames the boot allocator gives,
// lie in RAM the kernel cannot reach until the direct map exists. Until then each table frame is
// mapped at its own page of a 2 MiB window, KVA_BOOT_WINDOW (g_image_l1's last entry, beyond the
// image's 32 MiB), through a static level-0 table in .bss. Once the direct map is complete every
// frame is reached through it, and the window is emptied.
#include "kmem.hpp"

#include "boot.hpp"
#include "facts/facts.hpp"
#include "intc.hpp"
#include "kspace.hpp"
#include "kworld.hpp"
#include "sbi_early.hpp"

#include <crucible/barrier.hpp>
#include <kaos/abi/ring.h>
#include <kaos/memory/boot_alloc.hpp>
#include <kaos/memory/buddy.hpp>
#include <kaos/memory/frame_table.hpp>
#include <libc-min/string.h>
#include <span>
#include <utility>

namespace kaos::crucible {

u64 g_dmap_pa_base;
u64 g_dmap_va_base;
VmMode g_vm_mode = VmMode::Sv39;
bool g_dmap_ready;
bool g_upper_sealed;
u32 g_first_pfn;

u64 image_pa(const void* p)
{
	return reinterpret_cast<u64>(p) - g_early_result.offset;
}

namespace {

using FW = KernelFrameWorld;
constinit sv::PaRange g_dmap_ranges[boot::MAX_RAM_RANGES + boot::MAX_RESERVED]{};
constinit u32 g_dmap_range_count = 0;
#define PAGETABLE [[gnu::section(".bss.pagetables")]] alignas(4096)
PAGETABLE u64 g_root48[sv::kPtes];      // the Sv48 L3 root (LLD-01.1 §4.4)
PAGETABLE u64 g_boot_window[sv::kPtes]; // the boot window's level-0 table
u64 g_window_pa[sv::kPtes];
u32 g_window_used;
u64 g_boot_tables;

mem::RamMap g_ram;
mem::BootAlloc g_ba;
mem::Node g_node;
mem::Magazine g_mags[layout::MAX_CORES];

// The contiguous pool in MiB unless kaos.contig= says: with a Low zone, whose devices have no
// other memory, or without (LLD-02.4 §4.4).
constexpr u64 CONTIG_LOW_MB = 64, CONTIG_MB = 16;
constexpr u32 kWindowL1 = 511;
static_assert(layout::KVA_BOOT_WINDOW == layout::KERNEL_LINK_BASE + kWindowL1 * MEGA);

inline void sfence_va(u64 va)
{
	asm volatile("sfence.vma %0, zero" : : "r"(va) : "memory");
}
inline void sfence_all()
{
	asm volatile("sfence.vma zero, zero" : : : "memory");
}
inline u64 read_satp()
{
	u64 v;
	asm volatile("csrr %0, satp" : "=r"(v));
	return v;
}
inline void write_satp(u64 v)
{
	asm volatile("csrw satp, %0" : : "r"(v) : "memory");
}

inline bool in_image(u64 pa)
{
	const u64 lo = image_pa(__image_start);
	return pa >= lo && pa < lo + u64(reinterpret_cast<uptr>(__image_end) -
	                                 reinterpret_cast<uptr>(__image_start));
}

void* window_map(u64 pa)
{
	if (g_window_used == 0) {
		g_image_l1[kWindowL1] = pte_table(image_pa(g_boot_window));
		sfence_all();
	}
	if (g_window_used == sv::kPtes) {
		kpanic("boot window full", pa);
	}
	const u32 i = g_window_used++;
	g_window_pa[i] = pa;
	g_boot_window[i] = pte_leaf(pa, PTE_KERN_RW);
	const u64 va = layout::KVA_BOOT_WINDOW + u64(i) * PAGE_SIZE;
	sfence_va(va);
	return reinterpret_cast<void*>(va);
}

// The table code's view of physical memory at boot (sv::KernelPhys).
struct BootPhys {
	u64* table(u64 pa) { return static_cast<u64*>(phys_to_virt(pa)); }
	u64 take_table()
	{
		const u64 pa = mem::pa_of(boot_alloc(1));
		void* p = g_dmap_ready ? reinterpret_cast<void*>(dmap_va(pa)) : window_map(pa);
		zero_page(p);
		g_boot_tables++;
		return pa;
	}
};

void kmap_or_panic(u64 va, u64 pa, u64 len, u64 perm, u8 max_level, const char* what)
{
	BootPhys ph;
	if (const sv::KStatus s = sv::kmap(kernel_root(), ph, va, pa, len, perm, max_level);
	    s != sv::KStatus::ok) {
		kpanic3(what, "kmap", u64(s), "");
	}
}

// LLD-01.1 §4.4: Sv48 only when asked, every usable hart has it, and satp keeps mode 9.
bool try_sv48(const boot::BootFacts& f)
{
	if (f.opt.vm != 48) {
		return false;
	}
	for (u32 i = 0; i < f.hart_count; i++) {
		if (f.harts[i].usable && f.harts[i].mmu < 48) {
			return false;
		}
	}
	g_root48[511] = pte_table(image_pa(g_kernel_root)); // the Sv39 root, as L2
	const u64 old = read_satp();
	write_satp(SATP_MODE_SV48 | (image_pa(g_root48) >> 12));
	sfence_all();
	if ((read_satp() >> 60) == 9) {
		return true;
	}
	write_satp(old);
	sfence_all();
	g_root48[511] = 0;
	return false;
}

// What the allocator must not hand out: each range whole, whatever pages it only touches.
u32 exclusions(const boot::BootFacts& f, const BootMemory& bm,
               mem::ByteRange (&ex)[mem::kMaxExcluded])
{
	u32 n = 0;
	for (u32 i = 0; i < f.reserved_count && n < mem::kMaxExcluded; i++) {
		ex[n++] = {f.reserved[i].base, f.reserved[i].size};
	}
	if (n + 4 > mem::kMaxExcluded) {
		kpanic("too many exclusions", f.reserved_count);
	}
	ex[n++] = {bm.load_pa, bm.image_size};
	ex[n++] = {f.dtb_pa, f.dtb_size};
	if (f.initrd.size != 0) {
		ex[n++] = {f.initrd.base, f.initrd.size};
	}
	if (f.panic_record_pa != 0) {
		ex[n++] = {f.panic_record_pa, PAGE_SIZE};
	}
	return n;
}

// ---- The attribute pool (LLD-02.4 §4.6) --------------------------------------------------------

constinit u64 g_kmap_lock = 0;          // a leaf: the direct map's tables after boot
constinit u64* g_attr_window = nullptr; // KVA_ATTR_WINDOW's level-1 table
constexpr u64 kBlockFrames = u64{1} << mem::kBlockOrder;
static_assert(kBlockFrames * PAGE_SIZE == MEGA);

// This core's window over the 2 MiB block at `pa`, uncached. Nothing else is done meanwhile.
class AttrWindow
{
  public:
	explicit AttrWindow(u64 pa)
	    : slot_(this_core().index), va_(layout::KVA_ATTR_WINDOW + slot_ * MEGA)
	{
		g_attr_window[slot_] = pte_leaf(pa, PTE_KERN_RW | sv::PBMT_NC << sv::PTE_PBMT_SHIFT);
		sfence_va(va_);
	}
	~AttrWindow()
	{
		g_attr_window[slot_] = 0;
		sfence_va(va_);
	}
	AttrWindow(const AttrWindow&) = delete;
	AttrWindow& operator=(const AttrWindow&) = delete;
	void* at(u64 offset) const { return reinterpret_cast<void*>(va_ + offset); }

  private:
	u64 slot_;
	uptr va_;
};

struct SparePhys { // at most one table, had before the lock
	u32 spare = 0;
	u64* table(u64 pa) { return static_cast<u64*>(phys_to_virt(pa)); }
	u64 take_table() { return mem::pa_of(std::exchange(spare, 0)); }
};

// alloc_within, with the attribute pool's free blocks given back until there is one.
mem::Pfn block_within(u8 order, const mem::Within& within, bool run)
{
	mem::Pfn p = mem::alloc_within<FW>(g_node, order, within, run);
	while (p == mem::kNoPfn && attr_shrink()) {
		p = mem::alloc_within<FW>(g_node, order, within, run);
	}
	return p;
}

} // namespace

// ---- kmem.hpp -----------------------------------------------------------------------------------

bool dmap_covers(u64 pa, u64 bytes)
{
	for (u32 i = 0; i < g_dmap_range_count; i++) {
		const sv::PaRange& r = g_dmap_ranges[i];
		if (pa < r.base + r.size && r.base < pa + bytes) {
			return true;
		}
	}
	return false;
}
void* phys_to_virt(u64 pa)
{
	if (g_dmap_ready) {
		return reinterpret_cast<void*>(dmap_va(pa));
	}
	if (in_image(pa)) {
		return reinterpret_cast<void*>(pa + g_early_result.offset);
	}
	const u64 page = pa & ~(PAGE_SIZE - 1);
	for (u32 i = 0; i < g_window_used; i++) {
		if (g_window_pa[i] == page) {
			return reinterpret_cast<void*>(layout::KVA_BOOT_WINDOW + u64(i) * PAGE_SIZE +
			                               (pa - page));
		}
	}
	kpanic("no virtual address before the direct map for", pa);
}

void zero_page(void* p)
{
	memset(p, 0, PAGE_SIZE);
}

sv::KRoot kernel_root()
{
	if (g_vm_mode == VmMode::Sv48) {
		return {image_pa(g_root48), 4, g_upper_sealed};
	}
	return {image_pa(g_kernel_root), 3, g_upper_sealed};
}

u32 boot_alloc(u64 pages, u64 align)
{
	if (g_ba.closed()) {
		kpanic("boot_alloc after the frame table closed it", pages);
	}
	const mem::Pfn p = g_ba.alloc(pages, align);
	if (p == mem::kNoPfn) {
		kpanic("boot_alloc: no frames for pages", pages);
	}
	return p;
}

u64 frames_total()
{
	return g_node.frames_total;
}

u64 frames_free()
{
	return FW::load(&g_node.frames_free, sync::Order::relaxed);
}

u32 frame_alloc(bool zero)
{
	Core* c;
	asm("mv %0, tp" : "=r"(c));
	u32 p = mem::alloc0<FW>(g_node, g_mags[c->index], zero);
	while (p == mem::kNoPfn && attr_shrink()) {
		p = mem::alloc0<FW>(g_node, g_mags[c->index], zero);
	}
	return p;
}

void frame_free(u32 pfn)
{
	Core* c;
	asm("mv %0, tp" : "=r"(c));
	mem::free0<FW>(g_node, g_mags[c->index], pfn);
}

bool attr_shrink()
{
	const mem::Pfn p = mem::alloc_attr<FW>(g_node, mem::kBlockOrder, {});
	if (p == mem::kNoPfn) {
		return false;
	}
	io_full_fence(); // what was stored uncached comes before any cached access
	const u64 pa = mem::pa_of(p);
	SparePhys ph;
	KernelWorld::lock(&g_kmap_lock);
	const sv::KStatus s = sv::dmap_restore_block(kernel_root(), ph, dmap_va(pa), pa, PTE_KERN_RW);
	KernelWorld::unlock(&g_kmap_lock);
	if (s != sv::KStatus::ok) {
		kpanic("attribute pool: restore", pa);
	}
	g_tlb.flush_kernel();
	mem::retag_block<FW>(g_node, p, false);
	mem::free_block<FW>(g_node, p, mem::kBlockOrder);
	return true;
}

bool run_convert(u32 pfn)
{
	const u64 pa = mem::pa_of(pfn);
	const uptr va = dmap_va(pa);
	SparePhys ph;
	if (g_vm_mode == VmMode::Sv48) { // where a 1 GiB leaf may have to be split
		ph.spare = frame_alloc(true);
	}
	io_full_fence();
	cache::flush(reinterpret_cast<const void*>(va), MEGA); // while it has a cached address
	io_full_fence();
	KernelWorld::lock(&g_kmap_lock);
	const sv::KStatus s = sv::dmap_remove_block(kernel_root(), ph, va);
	KernelWorld::unlock(&g_kmap_lock);
	if (ph.spare != 0) {
		frame_free(ph.spare);
	}
	if (s == sv::KStatus::no_memory) {
		return false;
	}
	if (s != sv::KStatus::ok) {
		kpanic("attribute pool: remove", pa);
	}
	g_tlb.flush_kernel();
	{
		// Again, for the lines a core fetched ahead of need between the first flush and now.
		const AttrWindow w(pa);
		cache::flush(w.at(0), MEGA);
		io_full_fence();
	}
	mem::retag_block<FW>(g_node, pfn, true);
	return true;
}

u32 run_alloc(u8 order, const mem::Within& within, bool uncached)
{
	if (!uncached || order > mem::kBlockOrder) {
		return block_within(order, within, true);
	}
	if (const mem::Pfn p = mem::alloc_attr<FW>(g_node, order, within); p != mem::kNoPfn) {
		return p;
	}
	const mem::Pfn p = block_within(mem::kBlockOrder, within, false);
	if (p == mem::kNoPfn) {
		return 0;
	}
	if (!run_convert(p)) {
		mem::free_block<FW>(g_node, p, mem::kBlockOrder);
		return 0;
	}
	mem::free_run<FW>(g_node, p + (1U << order), kBlockFrames - (u64{1} << order));
	return p;
}

void run_free(u32 pfn, u64 frames)
{
	mem::free_run<FW>(g_node, pfn, frames);
}

void run_zero(u32 pfn)
{
	const u64 pa = mem::pa_of(pfn);
	if (mem::meta<FW>(pfn).pool_of() == mem::Pool::Attr) {
		const AttrWindow w(pa & ~(MEGA - 1));
		zero_page(w.at(pa & (MEGA - 1)));
	} else {
		zero_page(phys_to_virt(pa));
	}
}

u32 frame_alloc_within(const mem::Within& within, bool uncached)
{
	u32 p = 0;
	if (uncached) {
		p = run_alloc(0, within, true);
	} else {
		p = frame_alloc(false); // mostly in reach, and quicker
		if (p != 0 && !within.holds(p, u64{p} + 1)) {
			frame_free(p);
			p = block_within(0, within, false);
		}
	}
	if (p != 0) {
		run_zero(p);
	}
	return p;
}

u32 frames_alloc(u64 frames)
{
	const mem::Pfn p =
	    mem::alloc_block<FW>(g_node, u8(__builtin_ctzll(frames)), mem::ZonePref::General, true);
	return p == mem::kNoPfn ? 0 : p;
}

void frames_release(u32 pfn, u64 frames)
{
	mem::free_block<FW>(g_node, pfn, u8(__builtin_ctzll(frames)));
}

void boot_range_take(u64 pa, u64 pages)
{
	mem::reserved_take<FW>(g_node, mem::pfn_of(pa), mem::Pfn(mem::pfn_of(pa) + pages));
}

void boot_range_free(const boot::BootFacts& f, const BootMemory& bm, u64 pa, u64 size)
{
	mem::ByteRange ex[mem::kMaxExcluded];
	const u32 n = exclusions(f, bm, ex);
	const mem::Pfn end = mem::pfn_of(pa + size + PAGE_SIZE - 1);
	for (mem::Pfn p = mem::pfn_of(pa); p < end; p++) {
		u32 users = 0;
		for (u32 i = 0; i < n; i++) {
			users += ex[i].size != 0 && ex[i].base < mem::pa_of(p + 1) &&
			                 ex[i].base + ex[i].size > mem::pa_of(p)
			             ? 1
						 : 0;
		}
		if (users == 1 && g_ram.contains(p)) {
			mem::reserved_free<FW>(g_node, p, p + 1);
		}
	}
}

void frame_cache_drain()
{
	Core* c;
	asm("mv %0, tp" : "=r"(c));
	for (mem::Batch& b : g_mags[c->index].b) {
		if (b.count != 0) {
			mem::flush<FW>(g_node, b);
		}
	}
}

BootMemory boot_memory(boot::BootFacts& f, u64 load_pa, u64 image_size, boot::Report* report)
{
	BootMemory bm{};
	bm.load_pa = load_pa;
	bm.image_size = image_size;

	// Step 4 and 5: the mode, the span, the direct map's addresses.
	if (try_sv48(f)) {
		g_vm_mode = VmMode::Sv48;
	}
	const u8 vm = g_vm_mode == VmMode::Sv48 ? 48 : 39;
	g_dmap_pa_base = boot::apply_span(f, vm, report);
	g_dmap_va_base = vm == 48 ? layout::DMAP_BASE_SV48 : layout::DMAP_BASE_SV39;
	boot::check_initrd_overlap(f, load_pa, image_size);
	boot::panic_record_place(f, load_pa, image_size);

	// Step 6: the boot allocator over RAM minus everything in use.
	mem::ByteRange ram[boot::MAX_RAM_RANGES];
	for (u32 i = 0; i < f.ram_count; i++) {
		ram[i] = {f.ram[i].base, f.ram[i].size};
	}
	if (!g_ram.init(ram, f.ram_count)) {
		kpanic("RAM map refused; ranges", f.ram_count);
	}
	mem::ByteRange ex[mem::kMaxExcluded];
	const u32 nex = exclusions(f, bm, ex);
	if (const auto r = g_ba.init(g_ram, ex, nex); r != mem::BootAlloc::Init::Ok) {
		kpanic("boot allocator refused", u64(r));
	}

	// The direct map: RAM minus no-map reservations, in the largest leaves that fit.
	sv::PaRange rr[boot::MAX_RAM_RANGES], nomap[boot::MAX_RESERVED];
	auto& dm = g_dmap_ranges;
	u32 nn = 0;
	for (u32 i = 0; i < f.ram_count; i++) {
		rr[i] = {f.ram[i].base, f.ram[i].size};
	}
	for (u32 i = 0; i < f.reserved_count; i++) {
		if (f.reserved[i].flags & boot::MEM_NO_MAP) {
			nomap[nn++] = {f.reserved[i].base, f.reserved[i].size};
		}
	}
	u32 ndm = sizeof(dm) / sizeof(dm[0]);
	if (!sv::dmap_ranges(rr, f.ram_count, nomap, nn, dm, ndm)) {
		kpanic("direct map ranges", ndm);
	}
	for (u32 i = 0; i < ndm; i++) {
		// Under Sv39 a 1 GiB leaf is an entry of the root, which every user root copies: no 2 MiB
		// could ever leave it (LLD-02.4 §4.6).
		kmap_or_panic(dmap_va(dm[i].base), dm[i].base, dm[i].size, PTE_KERN_RW, vm == 48 ? 2 : 1,
		              "direct map");
		bm.dmap_bytes += dm[i].size;
	}
	bm.dmap_ranges = g_dmap_range_count = ndm;
	bm.window_slots = g_window_used;
	g_dmap_ready = true;
	for (u32 i = 0; i < g_window_used; i++) {
		g_boot_window[i] = 0; // every frame through the direct map now
	}
	g_image_l1[kWindowL1] = 0;
	sfence_all();

	// Step 7: the blob into frames, its rng-seed wiped (LLD-01.6 §4.8).
	if (f.dtb_size) {
		const u64 pages = (f.dtb_size + PAGE_SIZE - 1) / PAGE_SIZE;
		const u64 pa = mem::pa_of(boot_alloc(pages));
		auto* copy = reinterpret_cast<u8*>(dmap_va(pa));
		memcpy(copy, reinterpret_cast<const void*>(g_early_result.dtb_va), f.dtb_size);
		boot::wipe_rng_seed(std::span<u8>(copy, f.dtb_size));
		f.dtb_copy_pa = pa;
	}

	// The system log's pages (LLD-02.7 §4.10): the kernel's for good.
	bm.log_pa = mem::pa_of(boot_alloc(KAOS_LOG_PAGES));
	memset(phys_to_virt(bm.log_pa), 0, KAOS_LOG_PAGES * PAGE_SIZE);

	// Step 8: the early window goes (LLD-01.1 §4.3).
	g_kernel_root[layout::root_index(layout::KVA_EARLY)] = 0;
	g_kernel_root[layout::root_index(layout::KVA_EARLY) + 1] = 0;
	sfence_all();

	// The upper half's fixed tables (LLD-01.1 §2.2): per-core areas, the attribute pool's windows
	// and the first device entries. The frame window's come with the frame table below; the arenas'
	// with objects_init.
	{
		BootPhys ph;
		const sv::KRoot r = kernel_root();
		if (sv::klink(r, ph, layout::KVA_PERCORE, 1) != sv::KStatus::ok) {
			kpanic("per-core tables", 0);
		}
		sv::KStatus st = sv::KStatus::ok;
		g_attr_window = sv::detail::entry(r, ph, layout::KVA_ATTR_WINDOW, 1, st);
		if (g_attr_window == nullptr) {
			kpanic("attribute window's table", u64(st));
		}
		for (u32 i = 0; i < layout::KVA_DEVICE_TABLES; i++) {
			if (sv::klink(r, ph, layout::KVA_DEVICE + u64(i) * GIGA, 1) != sv::KStatus::ok) {
				kpanic("device tables", i);
			}
		}
	}

	// Step 9: the frame table (LLD-02.4 §4.1), then the boot allocator closes.
	g_first_pfn = g_ram.first();
	const bool mapped =
	    mem::frame_table_map<FW>(g_ba, g_ram, [](u64 wpage, mem::Pfn first, u64 pages) {
		    BootPhys ph;
		    return sv::kmap(kernel_root(), ph, layout::KVA_FRAMES + wpage * PAGE_SIZE,
			                mem::pa_of(first), pages * PAGE_SIZE, PTE_KERN_RW,
			                1) == sv::KStatus::ok;
	    });
	if (!mapped) {
		kpanic("frame table: no frames", 0);
	}
	bm.boot_tables = g_boot_tables;
	bm.boot_pages = g_ba.taken_pages();
	const mem::Pfn low_limit = mem::kNoPfn; // no fact says so yet (D-18)
	const u64 contig_mb = f.opt.contig_mb != boot::NO_CONTIG ? f.opt.contig_mb
	                      : low_limit != mem::kNoPfn         ? CONTIG_LOW_MB
	                                                         : CONTIG_MB;
	const mem::PfnRange contig =
	    mem::contig_place(g_ram, g_ba, low_limit, contig_mb * ((u64{1} << 20) / PAGE_SIZE));
	mem::frame_table_fill<FW>(g_node, g_ram, g_ba, low_limit, contig);
	bm.contig_pages = contig.pages();
	g_ba.close();
	bm.frames_total = g_node.frames_total;
	bm.frames_free = g_node.frames_free;
	return bm;
}

namespace {
struct DevicePhys {
	u64* table(u64 pa) { return static_cast<u64*>(phys_to_virt(pa)); }
	u64 take_table()
	{
		const u32 p = frame_alloc(true);
		return p ? mem::pa_of(p) : 0;
	}
};
constinit uptr g_device_next = layout::KVA_DEVICE;
} // namespace

uptr kmap_device(u64 pa, u64 len, u64 perm)
{
	if ((pa | len) & (PAGE_SIZE - 1) || len == 0) {
		kpanic("kmap_device unaligned", pa);
	}
	const uptr va = g_device_next;
	if (va + len > layout::KVA_DEVICE + u64(layout::KVA_DEVICE_TABLES) * GIGA) {
		return 0;
	}
	DevicePhys ph;
	if (sv::kmap(kernel_root(), ph, va, pa, len, perm, 0) != sv::KStatus::ok) {
		return 0;
	}
	sfence_all();
	g_device_next = va + len;
	return va;
}

void kmap_fresh(uptr va, u64 len)
{
	DevicePhys ph;
	constexpr u8 kMegaOrder = 9;
	static_assert(PAGE_SIZE << kMegaOrder == MEGA && kMegaOrder <= mem::kMaxOrder);
	for (u64 at = 0; at < len;) {
		// 2 MiB leaves where they fit and the node has a block that large.
		u32 p = 0;
		u64 size = MEGA;
		if (((va + at) & (MEGA - 1)) == 0 && len - at >= MEGA) {
			p = mem::alloc_block<FW>(g_node, kMegaOrder, mem::ZonePref::General, true);
		}
		if (p == 0) {
			p = frame_alloc(true);
			size = PAGE_SIZE;
		}
		if (p == 0 || sv::kmap(kernel_root(), ph, va + at, mem::pa_of(p), size, PTE_KERN_RW,
		                       size == MEGA ? 1 : 0) != sv::KStatus::ok) {
			kpanic("kmap_fresh", va + at);
		}
		at += size;
	}
	sfence_all();
}

namespace {
// The window's last MAX_CORES slots, one per core.
u32 scratch_slot()
{
	Core* c;
	asm("mv %0, tp" : "=r"(c));
	return sv::kPtes - 1 - u32(c->index);
}
} // namespace

// The window's table stays linked once used (every core writes the same value); an empty slot
// translates nothing.
uptr scratch_map(u64 pa, u64 perm)
{
	const u32 slot = scratch_slot();
	g_image_l1[kWindowL1] = pte_table(image_pa(g_boot_window));
	g_boot_window[slot] = pte_leaf(pa, perm);
	sfence_all();
	return layout::KVA_BOOT_WINDOW + u64(slot) * PAGE_SIZE;
}

void scratch_unmap()
{
	g_boot_window[scratch_slot()] = 0;
	sfence_all();
}

} // namespace kaos::crucible
