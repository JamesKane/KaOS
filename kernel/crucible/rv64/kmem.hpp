// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel's memory at boot (LLD-01.1 §4.6 steps 4-9; LLD-01.5 §4.8; LLD-02.4 §4.1, §5.2):
// the VM mode, the direct map, the kernel root and its seal, the boot allocator, the blob copy,
// the frame table, and the frame allocator's per-core magazines.
#pragma once

namespace kaos::boot {
class Report;
}

#include "layout.hpp"
#include "sv/ktables.hpp"

#include <cstdint>
#include <kaos/memory/frame.hpp>

namespace kaos::boot {
struct BootFacts;
}

namespace kaos::crucible {

// ---- the direct map (LLD-01.1 §2.2) ----------------------------------------------------------
extern u64 g_dmap_pa_base; // lowest RAM, rounded down to 1 GiB
extern u64 g_dmap_va_base; // DMAP_BASE_SV39 or DMAP_BASE_SV48
extern VmMode g_vm_mode;
extern bool g_dmap_ready;   // set at the end of step 6
extern bool g_upper_sealed; // LLD-01.5 §4.8: set before the first space_create (step 13)
extern u32 g_first_pfn;     // the frame table's first record

inline uptr dmap_va(u64 pa)
{
	return g_dmap_va_base + (pa - g_dmap_pa_base);
}
inline u64 dmap_pa(uptr va)
{
	return va - g_dmap_va_base + g_dmap_pa_base;
}

// Whether the direct map has any of [pa, pa + bytes): RAM the kernel manages.
bool dmap_covers(u64 pa, u64 bytes);

// LLD-01.5 §5.1: a table or frame by physical address. Before the direct map exists, only the
// image and the boot window's frames are reachable.
void* phys_to_virt(u64 pa);
// The image is linked at KERNEL_LINK_BASE and loaded elsewhere (LLD-01.1 §4.5).
u64 image_pa(const void* p);
void zero_page(void* p);

// The kernel's root for sv:: (Sv39: g_kernel_root; Sv48: the L3 root over it).
sv::KRoot kernel_root();

// panic.cpp's, for a check that failed: BOOT until the first program runs, then INVARIANT.
[[noreturn]] void kpanic(const char* what, u64 a);
// ASSERT.
[[noreturn]] void kpanic3(const char* what, const char* file, u64 line, const char* detail);

// What steps 4-9 did, for the boot line and the self-test.
struct BootMemory {
	u64 load_pa, image_size;
	u64 boot_tables;  // table frames taken for the kernel's mappings
	u64 window_slots; // of them, reached through the boot window before the direct map
	u64 dmap_bytes;   // mapped by the direct map
	u32 dmap_ranges;
	u64 log_pa;       // the system log's KAOS_LOG_PAGES
	u64 boot_pages;   // frames the boot allocator handed out
	u64 contig_pages; // the contiguous pool's
	u64 frames_total, frames_free;
};

// Steps 4-9 of LLD-01.1 §4.6, after the devicetree is parsed into `f` (step 2) and the command
// line into f.opt (step 3): the mode (and the switch to Sv48), the span, the boot allocator, the
// direct map, the blob copy, the early window's removal, the upper half's fixed tables and the
// frame table. Panics on any failure. The per-core areas follow (percore_init, harts.hpp).
BootMemory boot_memory(boot::BootFacts& f, u64 load_pa, u64 image_size, boot::Report* report);

// LLD-02.4 §5.2. boot_alloc panics if it cannot give the frames, or after the frame table closed
// it. frame_alloc and frame_free are order-0 frames through this core's magazine.
u32 boot_alloc(u64 pages, u64 align = 1);
u32 frame_alloc(bool zero); // 0: none left
void frame_free(u32 pfn);
// `frames` (a power of two) contiguous frames, zeroed, past the magazine; 0: none.
u32 frames_alloc(u64 frames);
void frames_release(u32 pfn, u64 frames);
// Frames a device reaches, and frames without the direct map (LLD-02.4 §4.4, §4.6). `uncached`: of
// the attribute pool, which grows by 2 MiB when it has none and gives them back when frame_alloc
// finds nothing. 0: none.
u32 frame_alloc_within(const mem::Within& within, bool uncached); // zeroed
// A block of 2^order frames, not zeroed. Uncached and above kBlockOrder, it has the direct map
// still: each 2 MiB of it is the caller's to take out with run_convert before its first use.
u32 run_alloc(u8 order, const mem::Within& within, bool uncached);
// One free 2 MiB block of the attribute pool back to the direct map and to its own zone, as
// frame_alloc does when it finds nothing. False: there is none.
bool attr_shrink();
bool run_convert(u32 pfn); // false: no memory for a table
void run_free(u32 pfn, u64 frames);
void run_zero(u32 pfn); // one frame, whichever way it is reached
// Gives this core's cached frames back: a hart about to stop would strand them.
void frame_cache_drain();
u64 frames_total(); // the node's counts now (LLD-02.4 §4.1)
u64 frames_free();

// What was kept from the allocator for boot: frames it goes on using, one unit each, and a byte
// range (all or part of one exclusion) it is done with: its whole pages, less those another
// exclusion has a part of.
void boot_range_take(u64 pa, u64 pages);
void boot_range_free(const boot::BootFacts& f, const BootMemory& bm, u64 pa, u64 size);

// Step 10 and the kernel's own devices (LLD-01.1 §4.8): [pa, pa + len) mapped at the next free
// KVA_DEVICE address with `perm` (PTE_KERN_RW, PBMT IO where the hart has Svpbmt); 0 when a
// table cannot be had. Before the seal only: the tables below the fixed device entries.
uptr kmap_device(u64 pa, u64 len, u64 perm);
// Fresh zeroed frames, charged to the kernel, mapped RW at [va, va + len) in the upper half.
// Panics when there are none.
void kmap_fresh(uptr va, u64 len);
// One page at this core's own slot of KVA_BOOT_WINDOW with the leaf bits `perm` (the probes'
// scratch translation, LLD-01.3 §4.8), and its removal. Fenced on this hart only: no other uses
// the slot.
uptr scratch_map(u64 pa, u64 perm);
void scratch_unmap();

} // namespace kaos::crucible
