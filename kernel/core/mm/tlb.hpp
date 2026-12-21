// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The core's TLB side (LLD-01.5 §3.2, §4.4-§4.6, §5.3): ASIDs by generation with the fast path
// and the eager rollover, `switch_to` with its join fence, the local half of `flush`, and the
// spurious-fault fix. Portable over a platform `P`, which the kernel binds to the RV64 Crucible
// functions and Crucible-Host to its machine, so the host tests run this code unchanged.
//
// P provides:
//   u32 self();                    CoreTlb& core_tlb(u32 core);   u64 started();   (a CoreMask)
//   void switch_space(u64 root_pa, u16 asid, bool join_fence);
//   void tlb_flush(u16 asid, const u64* va, u32 n, bool all);   void tlb_flush_all();
//   void icache_sync_local();      void full_fence();
//   void lock();  void unlock();   (g_asid_lock, a leaf lock)
//   void flush_all_others(u64 mask);              rollover step 3's FLUSH_ALL to `mask`, answered
//   void shootdown(u64 mask, const sv::Gather&);  §4.5's remote part
// The last two are LLD-01.5 §4.7's protocol, which M3.shoot brings; until then the kernel runs
// on one core and the host binds them to direct flushes on the target cores.
//
// KAOS_ASID_FLAW_NO_RESERVE builds asid_rollover's control.
#pragma once

#include <cstddef>
#include <cstdint>

#include <sv/space.hpp>

namespace kaos::core::mm {

using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
namespace sv = kaos::crucible::sv;

// §3.2, in the core record (LLD-02.5 places it at CORE_TLB).
struct CoreTlb {
    u64 shoot_in;        // atomic: bit i = core i's request waits for this core
    u64 active_asid;     // atomic: the asid word loaded in satp; 0 after a rollover took it
    u64 reserved_asid;   // under the lock: the word kept for this core across a rollover
    u64 loaded_root;     // root PA in satp
    u64 loaded_space;    // Space* loaded, or 0 for the kernel's root
    u32 spurious, sent, answered;
    u32 pad_[3];
};
static_assert(sizeof(CoreTlb) == 64 && offsetof(CoreTlb, loaded_root) == 24);

inline constexpr u32 ASID_NUMBER_BITS = 16;
inline constexpr u64 ASID_GEN_ONE = u64(1) << ASID_NUMBER_BITS;
inline constexpr u16 ASID_KERNEL = 0;
inline constexpr u32 ASID_MAP_WORDS = (u32(1) << ASID_NUMBER_BITS) / 64;

constexpr u16 asid_number(u64 a) { return u16(a & (ASID_GEN_ONE - 1)); }
constexpr bool same_gen(u64 a, u64 gen) { return (a & ~(ASID_GEN_ONE - 1)) == gen; }

namespace detail {
inline u64 ld(const u64* p) { return __atomic_load_n(p, __ATOMIC_RELAXED); }
inline void st(u64* p, u64 v) { __atomic_store_n(p, v, __ATOMIC_RELAXED); }
inline bool cas(u64* p, u64 expect, u64 want)
{
    return __atomic_compare_exchange_n(p, &expect, want, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
}
}  // namespace detail

template <class P>
class Tlb {
public:
    explicit constexpr Tlb(P& p) : p_(p) {}

    // §4.6: `bits` from the probe on core 0. Flush mode when there are no ASIDs to spare.
    void init(u32 bits, u32 cores_online)
    {
        bits_ = bits > ASID_NUMBER_BITS ? ASID_NUMBER_BITS : bits;
        flush_mode_ = bits_ == 0 || ((u64(1) << bits_) - 1) <= cores_online;
        gen_ = ASID_GEN_ONE;
        for (u64& w : map_) w = 0;
        map_[0] = 1;   // ASID_KERNEL
        cursor_ = 1;
        rollovers_ = 0;
    }
    bool flush_mode() const { return flush_mode_; }
    u32 asid_bits() const { return bits_; }
    u64 generation() const { return detail::ld(&gen_); }
    u64 rollovers() const { return rollovers_; }

    // From exit_to_user when the thread's space is not the one loaded (LLD-01.2 §4.4 step 2).
    void switch_to(sv::Space& s)
    {
        const u32 me = p_.self();
        CoreTlb& c = p_.core_tlb(me);
        if (flush_mode_) {
            join(me, s);
            p_.switch_space(s.root_pa, 0, false);
            p_.tlb_flush_all();   // covers the join fence too
            if (c.loaded_space && c.loaded_space != reinterpret_cast<u64>(&s))
                __atomic_fetch_and(&reinterpret_cast<sv::Space*>(c.loaded_space)->cores, ~bit(me),
                                   __ATOMIC_RELAXED);   // after the flush
            loaded(c, s);
            return;
        }
        u64 a = detail::ld(&s.asid);
        const u64 old = detail::ld(&c.active_asid);
        if (a != 0 && same_gen(a, generation()) && old != 0 && detail::cas(&c.active_asid, old, a)) {
            p_.switch_space(s.root_pa, asid_number(a), join(me, s));   // the fast path
            loaded(c, s);
            return;
        }
        p_.lock();
        a = detail::ld(&s.asid);
        if (a == 0 || !same_gen(a, generation())) a = new_asid(s);
        detail::st(&c.active_asid, a);
        p_.unlock();
        p_.switch_space(s.root_pa, asid_number(a), join(me, s));
        loaded(c, s);
    }

    // §4.6, after the teardown shootdown: no core holds the space's entries any more.
    void free_asid(sv::Space& s)
    {
        p_.lock();
        const u64 a = detail::ld(&s.asid);
        if (a != 0 && same_gen(a, generation()) && asid_number(a) != 0) clear_bit(asid_number(a));
        detail::st(&s.asid, 0);
        p_.unlock();
    }

    // §4.5, the local half; the remote half is P::shootdown. The caller then releases the batch's
    // tables and frames: nothing is freed before every target answered.
    void flush(sv::Gather& g)
    {
        if (g.empty()) return;
        p_.full_fence();   // the PTE stores before reading `cores` (pairs with join's fence)
        const u32 me = p_.self();
        if (!g.space) {    // kernel mappings: every started core, by address with no ASID
            p_.tlb_flush_global(g.va, g.n, g.all);
            if (g.icache) p_.icache_sync_local();
            if (const u64 t = p_.started() & ~bit(me)) p_.shootdown(t, g);
            return;
        }
        const u64 cores = detail::ld(&g.space->cores);
        const u16 n = flush_mode_ ? 0 : asid_number(detail::ld(&g.space->asid));
        if (cores & bit(me)) p_.tlb_flush(n, g.va, g.n, g.all);
        if (g.icache) p_.icache_sync_local();
        if (const u64 t = cores & p_.started() & ~bit(me)) p_.shootdown(t, g);
    }

    // §4.4: a fault whose PTE now allows the access is a stale "invalid" or weaker entry on this
    // core: fence locally and retry. False: a real fault for LLD-02.4.
    template <class Phys>
    bool fix_spurious(sv::Space& s, Phys& ph, u64 va, bool write, bool exec)
    {
        const sv::Translation t = sv::translate(s, ph, va);
        if (!t.ok || !(t.pte & PTE_U)) return false;
        if ((write && !(t.pte & PTE_W)) || (exec && !(t.pte & PTE_X)) || (!write && !exec && !(t.pte & PTE_R)))
            return false;
        const u64 page = va & ~(PAGE_SIZE - 1);
        p_.tlb_flush(flush_mode_ ? 0 : asid_number(detail::ld(&s.asid)), &page, 1, false);
        p_.core_tlb(p_.self()).spurious++;
        return true;
    }

private:
    static constexpr u64 PTE_U = crucible::PTE_U, PTE_W = crucible::PTE_W, PTE_X = crucible::PTE_X,
                         PTE_R = crucible::PTE_R, PAGE_SIZE = crucible::PAGE_SIZE;
    static constexpr u64 bit(u32 core) { return u64(1) << core; }

    void loaded(CoreTlb& c, sv::Space& s)
    {
        c.loaded_root = s.root_pa;
        c.loaded_space = reinterpret_cast<u64>(&s);
    }

    // Before the satp write: true when this core joined (switch_space then fences the ASID).
    bool join(u32 me, sv::Space& s)
    {
        if (detail::ld(&s.cores) & bit(me)) return false;
        __atomic_fetch_or(&s.cores, bit(me), __ATOMIC_RELAXED);
        p_.full_fence();   // pairs with flush()'s fence (Dekker)
        return true;
    }

    u64 numbers() const { return u64(1) << bits_; }
    bool test_bit(u64 n) const { return map_[n / 64] >> (n % 64) & 1; }
    void set_bit(u64 n) { map_[n / 64] |= u64(1) << (n % 64); }
    void clear_bit(u64 n) { map_[n / 64] &= ~(u64(1) << (n % 64)); }

    // Under the lock.
    u64 new_asid(sv::Space& s)
    {
        const u64 gen = generation();
        const u64 a = detail::ld(&s.asid);
        if (a != 0) {   // step 1: a number some core kept across a rollover stays the space's
            const u64 started = p_.started();
            for (u32 i = 0; i < 64; i++)
                if ((started >> i & 1) && p_.core_tlb(i).reserved_asid == a) {
                    const u64 keep = gen | asid_number(a);
                    p_.core_tlb(i).reserved_asid = keep;
                    detail::st(&s.asid, keep);
                    return keep;
                }
        }
        u64 n = take_number();
        if (n == 0) {   // step 3: the map is full
            rollover();
            n = take_number();
        }
        const u64 word = generation() | n;
        detail::st(&s.asid, word);
        detail::st(&s.cores, 0);   // no core holds entries of n in this generation
        return word;
    }

    u64 take_number()
    {
        for (u64 i = 0; i < numbers(); i++) {
            const u64 n = (cursor_ + i) % numbers();
            if (n != 0 && !test_bit(n)) {
                set_bit(n);
                cursor_ = n + 1;
                return n;
            }
        }
        return 0;
    }

    // Eager, so T4 holds at every instant. Under the lock.
    void rollover()
    {
        rollovers_++;
        __atomic_store_n(&gen_, gen_ + ASID_GEN_ONE, __ATOMIC_RELAXED);
        for (u64& w : map_) w = 0;
        map_[0] = 1;
        const u64 started = p_.started();
        for (u32 i = 0; i < 64; i++) {
            if (!(started >> i & 1)) continue;
            CoreTlb& c = p_.core_tlb(i);
            u64 r = __atomic_exchange_n(&c.active_asid, 0, __ATOMIC_RELAXED);
#ifndef KAOS_ASID_FLAW_NO_RESERVE
            if (r == 0) r = c.reserved_asid;
            c.reserved_asid = r;
            if (r) set_bit(asid_number(r));
#else
            (void)r;   // the control of asid_rollover: no number kept across the rollover
            c.reserved_asid = 0;
#endif
        }
        if (const u64 others = started & ~bit(p_.self())) p_.flush_all_others(others);
        p_.tlb_flush_all();
    }

    P& p_;
    u32 bits_ = 0;
    bool flush_mode_ = true;
    u64 gen_ = ASID_GEN_ONE;
    u64 cursor_ = 1;
    u64 rollovers_ = 0;
    u64 map_[ASID_MAP_WORDS] = {};
};

}  // namespace kaos::core::mm
