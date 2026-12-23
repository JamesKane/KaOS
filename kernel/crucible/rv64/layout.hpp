// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel's virtual layout and the translation constants (LLD-01.1 §2, §5). Every value is
// constexpr and checked here against LLD-01.1 §2.2's table of root indices; layout_test checks
// the rest. Built for the host too (layout_test, early_map_test).
#pragma once

#include <cstdint>

namespace kaos::crucible {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using uptr = std::uint64_t;

// ---- §2.1 translation -----------------------------------------------------------------------
inline constexpr u64 PAGE_SIZE = 4096;
inline constexpr u64 MEGA = u64(1) << 21;
inline constexpr u64 GIGA = u64(1) << 30;
inline constexpr u64 SATP_MODE_SV39 = u64(8) << 60;
inline constexpr u64 SATP_MODE_SV48 = u64(9) << 60;
inline constexpr unsigned SATP_ASID_SHIFT = 44;
inline constexpr u64 SATP_PPN_MASK = (u64(1) << 44) - 1;

inline constexpr u64 PTE_V = u64(1) << 0;
inline constexpr u64 PTE_R = u64(1) << 1;
inline constexpr u64 PTE_W = u64(1) << 2;
inline constexpr u64 PTE_X = u64(1) << 3;
inline constexpr u64 PTE_U = u64(1) << 4;
inline constexpr u64 PTE_G = u64(1) << 5;
inline constexpr u64 PTE_A = u64(1) << 6;
inline constexpr u64 PTE_D = u64(1) << 7;
inline constexpr unsigned PTE_PPN_SHIFT = 10;
inline constexpr u64 PTE_PPN_MASK = ((u64(1) << 44) - 1) << PTE_PPN_SHIFT; // bits 10-53

// A and D preset so Svade hardware never faults on kernel pages.
inline constexpr u64 PTE_KERN_RX = PTE_V | PTE_R | PTE_X | PTE_G | PTE_A | PTE_D;
inline constexpr u64 PTE_KERN_RO = PTE_V | PTE_R | PTE_G | PTE_A | PTE_D;
inline constexpr u64 PTE_KERN_RW = PTE_V | PTE_R | PTE_W | PTE_G | PTE_A | PTE_D;
inline constexpr u64 PTE_IDENT_RWX = PTE_V | PTE_R | PTE_W | PTE_X | PTE_A | PTE_D; // no G

constexpr u64 pte_leaf(u64 pa, u64 perm)
{
	return ((pa >> 12) << PTE_PPN_SHIFT) | perm;
}
constexpr u64 pte_table(u64 pa)
{
	return ((pa >> 12) << PTE_PPN_SHIFT) | PTE_V;
}
constexpr u64 pte_pa(u64 pte)
{
	return ((pte & PTE_PPN_MASK) >> PTE_PPN_SHIFT) << 12;
}

enum class VmMode : u8 { Sv39, Sv48 };

namespace layout {

// ---- §2.2 the virtual layout ----------------------------------------------------------------
inline constexpr uptr KERNEL_LINK_BASE = 0xFFFF'FFFF'8000'0000;
inline constexpr uptr KVA_EARLY = 0xFFFF'FFFF'0000'0000;
inline constexpr uptr KVA_DEVICE = 0xFFFF'FFF0'0000'0000;
inline constexpr uptr KVA_RESERVED = 0xFFFF'FFEE'0000'0000;
// Each core's 2 MiB of it: a block of the attribute pool for as long as the core zeroes in it.
inline constexpr uptr KVA_ATTR_WINDOW = KVA_RESERVED;
inline constexpr uptr KVA_PERCORE = 0xFFFF'FFEC'0000'0000;
inline constexpr uptr KVA_ARENAS = 0xFFFF'FFE4'0000'0000;
inline constexpr uptr KVA_FRAMES = 0xFFFF'FFE0'0000'0000;
inline constexpr uptr DMAP_BASE_SV39 = 0xFFFF'FFC0'0000'0000;
inline constexpr uptr DMAP_BASE_SV48 = 0xFFFF'FEE0'0000'0000;
inline constexpr uptr DMAP_END = 0xFFFF'FFDF'FFFF'FFFF; // inclusive, both modes
inline constexpr uptr USER_BASE = 0x0000'0000'0001'0000;
inline constexpr u32 KVA_DEVICE_TABLES = 4;
// The boot window (kmem.cpp): the image's level-1 table's last 2 MiB, beyond KERNEL_IMAGE_MAX,
// through which the direct map's own table frames are reached before it exists. Empty after
// boot step 6.
inline constexpr uptr KVA_BOOT_WINDOW = KERNEL_LINK_BASE + 511 * MEGA;

constexpr uptr user_top(VmMode m)
{
	return m == VmMode::Sv39 ? 0x0000'003F'FFFF'E000 : 0x0000'7FFF'FFFF'E000;
}
constexpr uptr support_page(VmMode m)
{
	return user_top(m);
} // second-last page

// The Sv39 root index of an upper-half address (also its level-2 index under Sv48 entry 511).
constexpr u32 root_index(uptr va)
{
	return u32((va >> 30) & 511);
}

// ---- §2.3 per-core area ---------------------------------------------------------------------
inline constexpr u32 MAX_CORES_LAYOUT = 512;
inline constexpr u32 MAX_CORES = 64;
inline constexpr uptr PERCORE_STRIDE = 0x1'0000;
inline constexpr uptr KSTACK_SIZE = uptr{16} * 1024;
inline constexpr uptr ESTACK_SIZE = uptr{4} * 1024;
inline constexpr uptr BOOT_STACK_SIZE = uptr{16} * 1024;
// §3.3: offsets within one core's area.
inline constexpr uptr PERCORE_KSTACK = 0x1000;
inline constexpr uptr PERCORE_KSTACK_TOP = 0x5000;
inline constexpr uptr PERCORE_ESTACK = 0x6000;
inline constexpr uptr PERCORE_ESTACK_TOP = 0x7000;
inline constexpr uptr PERCORE_RECORD = 0x8000;

constexpr uptr percore(u32 i)
{
	return KVA_PERCORE + uptr(i) * PERCORE_STRIDE;
}

// ---- §2.4 image -----------------------------------------------------------------------------
inline constexpr u64 IMAGE_TEXT_OFFSET = 0x20'0000;
inline constexpr u64 IMAGE_ALIGN = 4096;
inline constexpr u64 KERNEL_IMAGE_MAX = u64{32} * 1024 * 1024;
inline constexpr u64 IDENT_PA_LIMIT = u64(1) << 38;

// §2.2's table, by Sv39 root index.
static_assert(root_index(DMAP_BASE_SV39) == 256);
static_assert(root_index(KVA_FRAMES) == 384);
static_assert(root_index(KVA_ARENAS) == 400);
static_assert(root_index(KVA_PERCORE) == 432);
static_assert(root_index(KVA_RESERVED) == 440);
static_assert(root_index(KVA_DEVICE) == 448);
static_assert(root_index(KVA_EARLY) == 508);
static_assert(root_index(KERNEL_LINK_BASE) == 510);
static_assert((KVA_DEVICE - DMAP_BASE_SV39) >> 30 == 192);
static_assert(KVA_FRAMES - DMAP_BASE_SV39 == 128 * GIGA);
static_assert(DMAP_END + 1 - DMAP_BASE_SV48 == 1024 * GIGA);
static_assert(percore(MAX_CORES_LAYOUT - 1) + PERCORE_STRIDE <= KVA_RESERVED);
static_assert(KERNEL_IMAGE_MAX / MEGA == 16); // one level-1 table, 16 level-0 tables
static_assert(KVA_BOOT_WINDOW >= KERNEL_LINK_BASE + KERNEL_IMAGE_MAX &&
              root_index(KVA_BOOT_WINDOW) == 510);

} // namespace layout
} // namespace kaos::crucible
