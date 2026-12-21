// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The RAM map and the boot allocator (LLD-02.4 §3.2, §4.1). Plain data, no world: the boot
// allocator runs on core 0 alone, before the frame table exists.
//
// RamMap: the RAM ranges in frame numbers, aligned inward, sorted; pfn_is_ram is a binary search,
// so a frame number in a hole is refused before its record (which may be unmapped) is touched.
//
// BootAlloc: the usable list is RAM minus every excluded range (reserved ranges, the image, the
// blob, the initrd, the panic page; aligned outward). alloc takes from the TOP of the highest
// usable range that fits, so low memory, which the K1's DMA masters need, goes last; it never
// frees. Every allocation is recorded, so the frame table can mark the frames it took.
#pragma once

#include <cstdint>

#include "kaos/memory/frame.hpp"

namespace kaos::mem {

struct ByteRange {
    u64 base, size;
};
struct PfnRange {
    Pfn lo, hi;  // [lo, hi)
    constexpr u64 pages() const { return hi - lo; }
};

inline constexpr u32 kMaxRam = 32;       // LLD-01.6 MAX_RAM_RANGES
inline constexpr u32 kMaxExcluded = 40;  // MAX_RESERVED and the image, blob, initrd, panic page
inline constexpr u32 kMaxUsable = kMaxRam + kMaxExcluded;
inline constexpr u32 kMaxTaken = 64;

namespace detail {
constexpr u64 kMaxPa = (u64{1} << 44) - kPageSize;  // so an exclusive end still fits a Pfn
// Insertion sort by lo; n is small.
constexpr void sort_ranges(PfnRange* r, u32 n) {
    for (u32 i = 1; i < n; i++)
        for (u32 j = i; j > 0 && r[j].lo < r[j - 1].lo; j--) {
            PfnRange t = r[j];
            r[j] = r[j - 1];
            r[j - 1] = t;
        }
}
}  // namespace detail

class RamMap {
public:
    // False if a range lies beyond what a Pfn can name, or ranges overlap, or too many.
    constexpr bool init(const ByteRange* ram, u32 n) {
        n_ = 0;
        if (n > kMaxRam) return false;
        for (u32 i = 0; i < n; i++) {
            if (ram[i].size == 0) continue;
            u64 lo = (ram[i].base + kPageSize - 1) >> kPageShift;
            u64 hi = (ram[i].base + ram[i].size) >> kPageShift;
            if (ram[i].base + ram[i].size > detail::kMaxPa || ram[i].base + ram[i].size < ram[i].base)
                return false;
            if (lo == 0) lo = 1;  // frame 0 is never RAM (§2.2)
            if (hi > lo) r_[n_++] = {Pfn(lo), Pfn(hi)};
        }
        detail::sort_ranges(r_, n_);
        for (u32 i = 1; i < n_; i++)
            if (r_[i].lo < r_[i - 1].hi) return false;
        return n_ > 0;
    }
    constexpr bool contains(Pfn p) const {
        u32 lo = 0, hi = n_;
        while (lo < hi) {
            u32 mid = (lo + hi) / 2;
            if (p < r_[mid].lo)
                hi = mid;
            else if (p >= r_[mid].hi)
                lo = mid + 1;
            else
                return true;
        }
        return false;
    }
    constexpr Pfn first() const { return r_[0].lo; }
    constexpr Pfn end() const { return r_[n_ - 1].hi; }
    constexpr u32 count() const { return n_; }
    constexpr const PfnRange& operator[](u32 i) const { return r_[i]; }

private:
    PfnRange r_[kMaxRam]{};
    u32 n_ = 0;
};

class BootAlloc {
public:
    enum class Init : u8 { Ok, TooManyExcluded, TooManyRanges, NoUsable };

    constexpr Init init(const RamMap& ram, const ByteRange* excl, u32 n_excl) {
        n_usable_ = n_taken_ = 0;
        closed_ = false;
        if (n_excl > kMaxExcluded) return Init::TooManyExcluded;
        PfnRange ex[kMaxExcluded]{};
        u32 n_ex = 0;
        for (u32 i = 0; i < n_excl; i++) {
            if (excl[i].size == 0 || excl[i].base >= detail::kMaxPa) continue;
            u64 end = excl[i].base + excl[i].size;
            if (end < excl[i].base || end > detail::kMaxPa) end = detail::kMaxPa;
            ex[n_ex++] = {Pfn(excl[i].base >> kPageShift), Pfn((end + kPageSize - 1) >> kPageShift)};
        }
        detail::sort_ranges(ex, n_ex);
        for (u32 i = 0; i < ram.count(); i++) {
            Pfn cur = ram[i].lo, hi = ram[i].hi;
            for (u32 j = 0; j < n_ex && cur < hi; j++) {
                if (ex[j].hi <= cur || ex[j].lo >= hi) continue;
                if (ex[j].lo > cur && !add_usable({cur, ex[j].lo})) return Init::TooManyRanges;
                if (ex[j].hi > cur) cur = ex[j].hi;
            }
            if (cur < hi && !add_usable({cur, hi})) return Init::TooManyRanges;
        }
        for (u32 i = 0; i < n_usable_; i++) top_[i] = usable_[i].hi;
        return n_usable_ ? Init::Ok : Init::NoUsable;
    }

    // `pages` frames whose first is a multiple of `align` (a power of two, in pages). kNoPfn if
    // closed, if nothing fits, or if the allocation record is full (the caller panics: boot
    // cannot go on without the frames).
    constexpr Pfn alloc(u64 pages, u64 align = 1) {
        if (closed_ || pages == 0 || align == 0 || (align & (align - 1))) return kNoPfn;
        for (u32 i = n_usable_; i-- > 0;) {
            u64 top = top_[i];
            if (top - usable_[i].lo < pages) continue;
            u64 base = (top - pages) & ~(align - 1);
            if (base < usable_[i].lo) continue;
            Pfn b = Pfn(base), e = Pfn(base + pages);
            if (n_taken_ && taken_[n_taken_ - 1].lo == e) {
                taken_[n_taken_ - 1].lo = b;  // the usual case: each allocation just below the last
            } else {
                if (n_taken_ == kMaxTaken) return kNoPfn;
                taken_[n_taken_++] = {b, e};
            }
            top_[i] = b;  // the frames of [e, top) an alignment skipped stay usable
            return b;
        }
        return kNoPfn;
    }

    constexpr void close() { closed_ = true; }
    constexpr bool closed() const { return closed_; }
    constexpr u32 usable_count() const { return n_usable_; }
    constexpr const PfnRange& usable(u32 i) const { return usable_[i]; }
    constexpr u32 taken_count() const { return n_taken_; }
    constexpr const PfnRange& taken(u32 i) const { return taken_[i]; }
    constexpr u64 usable_pages() const {
        u64 n = 0;
        for (u32 i = 0; i < n_usable_; i++) n += usable_[i].pages();
        return n;
    }
    constexpr u64 taken_pages() const {
        u64 n = 0;
        for (u32 i = 0; i < n_taken_; i++) n += taken_[i].pages();
        return n;
    }
    constexpr bool is_taken(Pfn p) const {
        for (u32 i = 0; i < n_taken_; i++)
            if (p >= taken_[i].lo && p < taken_[i].hi) return true;
        return false;
    }

private:
    constexpr bool add_usable(PfnRange r) {
        if (n_usable_ == kMaxUsable) return false;
        usable_[n_usable_++] = r;
        return true;
    }
    PfnRange usable_[kMaxUsable]{};
    Pfn top_[kMaxUsable]{};
    u32 n_usable_ = 0;
    PfnRange taken_[kMaxTaken]{};
    u32 n_taken_ = 0;
    bool closed_ = false;
};

}  // namespace kaos::mem
