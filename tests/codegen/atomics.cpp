// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// codegen-atomics (LLD-01.3 §8.3): one function per row of §4.2's C++ atomics table, §4.1's
// barriers, §4.3's MMIO accessors and §4.5's CMOs, compiled with the kernel's flags. The
// expected instructions are in atomics.table; check-codegen matches each function's
// disassembly against it.
#include <atomic>
#include <crucible/barrier.hpp>
#include <cstdint>
#include <kstd/atomic.hpp>

using u64 = std::uint64_t;
using u32 = std::uint32_t;
namespace c = kaos::crucible;

#define F extern "C" [[gnu::used]]

// ---- §4.2: C++ atomics ----
F u64 load_relaxed(std::atomic<u64>& a)
{
	return a.load(std::memory_order_relaxed);
}
F u64 load_acquire(std::atomic<u64>& a)
{
	return a.load(std::memory_order_acquire);
}
F u64 load_seq_cst(std::atomic<u64>& a)
{
	return a.load(std::memory_order_seq_cst);
}
F void store_relaxed(std::atomic<u64>& a, u64 v)
{
	a.store(v, std::memory_order_relaxed);
}
F void store_release(std::atomic<u64>& a, u64 v)
{
	a.store(v, std::memory_order_release);
}
F void store_seq_cst(std::atomic<u64>& a, u64 v)
{
	a.store(v, std::memory_order_seq_cst);
}
F u64 fetch_add_relaxed(std::atomic<u64>& a, u64 v)
{
	return a.fetch_add(v, std::memory_order_relaxed);
}
F u64 fetch_add_acquire(std::atomic<u64>& a, u64 v)
{
	return a.fetch_add(v, std::memory_order_acquire);
}
F u64 fetch_add_release(std::atomic<u64>& a, u64 v)
{
	return a.fetch_add(v, std::memory_order_release);
}
F u64 fetch_add_acq_rel(std::atomic<u64>& a, u64 v)
{
	return a.fetch_add(v, std::memory_order_acq_rel);
}
F u64 fetch_add_seq_cst(std::atomic<u64>& a, u64 v)
{
	return a.fetch_add(v, std::memory_order_seq_cst);
}
F u32 fetch_add32_acq_rel(std::atomic<u32>& a, u32 v)
{
	return a.fetch_add(v, std::memory_order_acq_rel);
}
F u64 exchange_acquire(std::atomic<u64>& a, u64 v)
{
	return a.exchange(v, std::memory_order_acquire);
}
F u64 fetch_and_release(std::atomic<u64>& a, u64 v)
{
	return a.fetch_and(v, std::memory_order_release);
}
F u64 fetch_or_relaxed(std::atomic<u64>& a, u64 v)
{
	return a.fetch_or(v, std::memory_order_relaxed);
}
F u64 fetch_max_unsigned(u64* p, u64 v)
{
	return __atomic_fetch_max(p, v, __ATOMIC_ACQ_REL);
}
F long fetch_max_signed(long* p, long v)
{
	return __atomic_fetch_max(p, v, __ATOMIC_ACQ_REL);
}
F bool cas_acq_rel(std::atomic<u64>& a, u64& e, u64 d)
{
	return a.compare_exchange_strong(e, d, std::memory_order_acq_rel, std::memory_order_acquire);
}
F unsigned char fetch_add8(std::atomic<unsigned char>& a)
{
	return a.fetch_add(1, std::memory_order_relaxed);
}
F void fence_acquire()
{
	std::atomic_thread_fence(std::memory_order_acquire);
}
F void fence_release()
{
	std::atomic_thread_fence(std::memory_order_release);
}
F void fence_acq_rel()
{
	std::atomic_thread_fence(std::memory_order_acq_rel);
}
F void fence_seq_cst()
{
	std::atomic_thread_fence(std::memory_order_seq_cst);
}

// kstd::cas, instantiated for both widths (its symbols are what check-atomics audits).
F bool kstd_cas64(std::atomic<u64>& a, u64& e, u64 d, std::memory_order o)
{
	return kstd::cas(a, e, d, o);
}
F bool kstd_cas32(std::atomic<u32>& a, u32& e, u32 d, std::memory_order o)
{
	return kstd::cas(a, e, d, o);
}

// ---- §4.1: Crucible barriers ----
F u64 crucible_load_acquire64(const u64* p)
{
	return c::load_acquire(p);
}
F u32 crucible_load_acquire32(const u32* p)
{
	return c::load_acquire(p);
}
F void crucible_store_release64(u64* p, u64 v)
{
	c::store_release(p, v);
}
F void crucible_store_release32(u32* p, u32 v)
{
	c::store_release(p, v);
}
F void crucible_full_fence()
{
	c::full_fence();
}
F void crucible_acquire_fence()
{
	c::acquire_fence();
}
F void crucible_release_fence()
{
	c::release_fence();
}
F void crucible_dma_fence()
{
	c::dma_fence();
}
F void crucible_io_read_fence()
{
	c::io_read_fence();
}
F void crucible_io_full_fence()
{
	c::io_full_fence();
}
F void crucible_sync_icache_local()
{
	c::sync_icache_local();
}

// ---- §4.3: MMIO ----
F u32 mmio_read32(const volatile void* a)
{
	return c::mmio::read32(a);
}
F void mmio_write32(volatile void* a, u32 v)
{
	c::mmio::write32(a, v);
}
F u32 mmio_read32_relaxed(const volatile void* a)
{
	return c::mmio::read32_relaxed(a);
}
F void mmio_write32_relaxed(volatile void* a, u32 v)
{
	c::mmio::write32_relaxed(a, v);
}
F unsigned char mmio_read8(const volatile void* a)
{
	return c::mmio::read8(a);
}
F void mmio_write16(volatile void* a, std::uint16_t v)
{
	c::mmio::write16(a, v);
}
F u64 mmio_read64(const volatile void* a)
{
	return c::mmio::read64(a);
}
F void mmio_write64_relaxed(volatile void* a, u64 v)
{
	c::mmio::write64_relaxed(a, v);
}

// ---- §4.5: one CMO each ----
F void cmo_clean(std::uintptr_t a)
{
	c::cache::cbo_clean(a);
}
F void cmo_flush(std::uintptr_t a)
{
	c::cache::cbo_flush(a);
}
F void cmo_zero(std::uintptr_t a)
{
	c::cache::cbo_zero(a);
}
