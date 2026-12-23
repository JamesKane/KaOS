// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a lease covers (LLD-02.6 §3.1, §4.2): whether a spec makes sense, lies inside another, and
// is apart from another. Arithmetic only.
#pragma once

#include "slots.hpp"

#include <kaos/memory/frame.hpp>

namespace kaos::core::hw {

inline constexpr uint32_t kDmaFlags = uint32_t{KAOS_DMA_COHERENT} | KAOS_DMA_OWN_MMU;
inline constexpr uint64_t kPhysEnd = uint64_t{1} << 56;
inline constexpr uint64_t kTrapFns = uint64_t{2} << KAOS_TRAP_FN_FW_REG;

// [a, a + n) and [b, b + m), which do not wrap.
constexpr bool overlap(uint64_t a, uint64_t n, uint64_t b, uint64_t m)
{
	return n != 0 && m != 0 && a < b + m && b < a + n;
}
constexpr bool within(uint64_t a, uint64_t n, uint64_t b, uint64_t m)
{
	return a >= b && n <= m && a - b <= m - n;
}

constexpr bool spec_valid(const kaos_lease_spec& s)
{
	for (const kaos_range& r : s.mmio) {
		if (r.pages != 0 && (r.base % mem::kPageSize != 0 || r.base >= kPhysEnd ||
		                     r.pages > (kPhysEnd - r.base) / mem::kPageSize)) {
			return false;
		}
	}
	for (const kaos_dma_id& d : s.dma) {
		if (d.count == 0) {
			continue;
		}
		if (d.unit != 0 || (d.flags & ~kDmaFlags) != 0 || d.nwin == 0 || d.nwin > 2 ||
		    uint64_t{d.first} + d.count > uint64_t{1} << 32 || d.reserved[0] != 0 ||
		    d.reserved[1] != 0 || d.reserved[2] != 0) {
			return false;
		}
		for (uint32_t i = 0; i < d.nwin; i++) {
			const kaos_reach_win& w = d.win[i];
			if (w.phys_lo > w.phys_hi || w.phys_lo % mem::kPageSize != 0 ||
			    (w.phys_hi + 1) % mem::kPageSize != 0 || w.bus_offset % mem::kPageSize != 0) {
				return false;
			}
		}
	}
	for (const kaos_wire& w : s.wires) {
		if (w.count != 0 && (w.first == 0 || uint64_t{w.first} + w.count > uint64_t{1} << 16)) {
			return false;
		}
	}
	return s.trap_mask < kTrapFns && (s.flags & ~uint32_t{KAOS_LEASE_SPEC_PINNED}) == 0;
}

constexpr bool covers_mmio(const kaos_lease_spec& s, uint64_t base, uint64_t pages)
{
	for (const kaos_range& r : s.mmio) {
		if (within(base, pages * mem::kPageSize, r.base, r.pages * mem::kPageSize)) {
			return true;
		}
	}
	return false;
}
constexpr bool covers_wires(const kaos_lease_spec& s, uint32_t first, uint32_t count)
{
	for (const kaos_wire& w : s.wires) {
		if (within(first, count, w.first, w.count)) {
			return true;
		}
	}
	return false;
}
// The entry with a device's id, or null.
constexpr const kaos_dma_id* dma_of(const kaos_lease_spec& s, uint64_t device_id)
{
	for (const kaos_dma_id& d : s.dma) {
		if (d.unit == device_id >> 32 && within(uint32_t(device_id), 1, d.first, d.count)) {
			return &d;
		}
	}
	return nullptr;
}

constexpr bool reach_within(const kaos_dma_id& d, const kaos_dma_id& in)
{
	for (uint32_t i = 0; i < d.nwin; i++) {
		bool ok = false;
		for (uint32_t k = 0; k < in.nwin; k++) {
			ok = ok ||
			     (d.win[i].bus_offset == in.win[k].bus_offset &&
			      d.win[i].phys_lo >= in.win[k].phys_lo && d.win[i].phys_hi <= in.win[k].phys_hi);
		}
		if (!ok) {
			return false;
		}
	}
	return true;
}
// Of a lease with the spec `of`; the quota of message interrupts is the lease's to count.
constexpr bool spec_inside(const kaos_lease_spec& s, const kaos_lease_spec& of)
{
	for (const kaos_range& r : s.mmio) {
		if (r.pages != 0 && !covers_mmio(of, r.base, r.pages)) {
			return false;
		}
	}
	for (const kaos_dma_id& d : s.dma) {
		if (d.count == 0) {
			continue;
		}
		bool ok = false;
		for (const kaos_dma_id& p : of.dma) {
			ok = ok ||
			     (p.unit == d.unit && within(d.first, d.count, p.first, p.count) &&
			      (d.flags & ~uint32_t{p.flags} & KAOS_DMA_COHERENT) == 0 &&
			      ((uint32_t{d.flags} ^ p.flags) & KAOS_DMA_OWN_MMU) == 0 && reach_within(d, p));
		}
		if (!ok) {
			return false;
		}
	}
	for (const kaos_wire& w : s.wires) {
		if (w.count != 0 && !covers_wires(of, w.first, w.count)) {
			return false;
		}
	}
	const bool bus = s.bus_lo > s.bus_hi || (s.bus_segment == of.bus_segment &&
	                                         s.bus_lo >= of.bus_lo && s.bus_hi <= of.bus_hi);
	return bus && s.contexts <= of.contexts && (s.trap_mask & ~of.trap_mask) == 0;
}

constexpr bool meets_mmio(const kaos_lease_spec& s, uint64_t base, uint64_t pages)
{
	for (const kaos_range& r : s.mmio) {
		if (overlap(base, pages * mem::kPageSize, r.base, r.pages * mem::kPageSize)) {
			return true;
		}
	}
	return false;
}
constexpr bool meets_wires(const kaos_lease_spec& s, uint32_t first, uint32_t count)
{
	for (const kaos_wire& w : s.wires) {
		if (overlap(first, count, w.first, w.count)) {
			return true;
		}
	}
	return false;
}
constexpr bool specs_meet(const kaos_lease_spec& a, const kaos_lease_spec& b)
{
	for (const kaos_range& r : a.mmio) {
		if (meets_mmio(b, r.base, r.pages)) {
			return true;
		}
	}
	for (const kaos_dma_id& d : a.dma) {
		for (const kaos_dma_id& e : b.dma) {
			if (d.unit == e.unit && overlap(d.first, d.count, e.first, e.count)) {
				return true;
			}
		}
	}
	for (const kaos_wire& w : a.wires) {
		if (meets_wires(b, w.first, w.count)) {
			return true;
		}
	}
	return a.bus_lo <= a.bus_hi && b.bus_lo <= b.bus_hi && a.bus_segment == b.bus_segment &&
	       a.bus_lo <= b.bus_hi && b.bus_lo <= a.bus_hi;
}

} // namespace kaos::core::hw
