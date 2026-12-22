// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Crucible-RV64's barriers, MMIO accessors and cache maintenance (LLD-01.3 §4.1, §4.3, §4.5):
// the RVWMO sequences, each an asm statement with a "memory" clobber, so the compiler neither
// moves memory accesses across it nor splits or merges it. Included through
// kernel/core/crucible/barrier.hpp; codegen-atomics holds each one to LLD-01.3's tables.
//
// The CMOs are assembled with `.option arch, +zicbom` (or +zicboz): the kernel's -march has
// neither, because whether the hart has them is a boot fact, not a build choice.
#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace kaos::crucible {

// ---- §4.1 barriers --------------------------------------------------------------------------

template <class T> [[gnu::always_inline]] inline T load_acquire(const T* p)
{
	static_assert(std::is_same_v<T, std::uint32_t> || std::is_same_v<T, std::uint64_t>);
	T v;
	if constexpr (sizeof(T) == 8) {
		asm volatile("ld %0, 0(%1)\n\tfence r, rw" : "=r"(v) : "r"(p) : "memory");
	} else {
		asm volatile("lw %0, 0(%1)\n\tfence r, rw" : "=r"(v) : "r"(p) : "memory");
	}
	return v;
}

template <class T> [[gnu::always_inline]] inline void store_release(T* p, T v)
{
	static_assert(std::is_same_v<T, std::uint32_t> || std::is_same_v<T, std::uint64_t>);
	if constexpr (sizeof(T) == 8) {
		asm volatile("fence rw, w\n\tsd %0, 0(%1)" : : "r"(v), "r"(p) : "memory");
	} else {
		asm volatile("fence rw, w\n\tsw %0, 0(%1)" : : "r"(v), "r"(p) : "memory");
	}
}

[[gnu::always_inline]] inline void full_fence()
{
	asm volatile("fence rw, rw" ::: "memory");
}
[[gnu::always_inline]] inline void acquire_fence()
{
	asm volatile("fence r, rw" ::: "memory");
}
[[gnu::always_inline]] inline void release_fence()
{
	asm volatile("fence rw, w" ::: "memory");
}
[[gnu::always_inline]] inline void io_read_fence()
{
	asm volatile("fence i, r" ::: "memory");
}
[[gnu::always_inline]] inline void io_full_fence()
{
	asm volatile("fence iorw, iorw" ::: "memory");
}
[[gnu::always_inline]] inline void sync_icache_local()
{
	asm volatile("fence.i" ::: "memory");
}

// The coherent handover (§4.5, "CPU -> device, device reads"): memory writes before the
// device's next access.
[[gnu::always_inline]] inline void dma_fence()
{
	asm volatile("fence w, o" ::: "memory");
}

// ---- §4.3 MMIO --------------------------------------------------------------------------------

namespace mmio {

#define KAOS_MMIO_ACCESSORS(bits, type, load, store)                                               \
	[[gnu::always_inline]] inline type read##bits(const volatile void* a)                          \
	{                                                                                              \
		type v;                                                                                    \
		asm volatile(load " %0, 0(%1)\n\tfence i, r" : "=r"(v) : "r"(a) : "memory");               \
		return v;                                                                                  \
	}                                                                                              \
	[[gnu::always_inline]] inline void write##bits(volatile void* a, type v)                       \
	{                                                                                              \
		asm volatile("fence w, o\n\t" store " %0, 0(%1)" : : "r"(v), "r"(a) : "memory");           \
	}                                                                                              \
	[[gnu::always_inline]] inline type read##bits##_relaxed(const volatile void* a)                \
	{                                                                                              \
		type v;                                                                                    \
		asm volatile(load " %0, 0(%1)" : "=r"(v) : "r"(a) : "memory");                             \
		return v;                                                                                  \
	}                                                                                              \
	[[gnu::always_inline]] inline void write##bits##_relaxed(volatile void* a, type v)             \
	{                                                                                              \
		asm volatile(store " %0, 0(%1)" : : "r"(v), "r"(a) : "memory");                            \
	}

KAOS_MMIO_ACCESSORS(8, std::uint8_t, "lbu", "sb")
KAOS_MMIO_ACCESSORS(16, std::uint16_t, "lhu", "sh")
KAOS_MMIO_ACCESSORS(32, std::uint32_t, "lw", "sw")
KAOS_MMIO_ACCESSORS(64, std::uint64_t, "ld", "sd")
#undef KAOS_MMIO_ACCESSORS

} // namespace mmio

// ---- §4.5, §4.6 cache maintenance (cache.cpp) -------------------------------------------------

namespace cache {

void clean(const void* p, std::size_t n);
void flush(const void* p, std::size_t n);
void zero_frame(void* frame);
const CacheFacts& facts();
void set_facts(const CacheFacts& f);
#if KAOS_DEBUG
// The blocks cleaned and flushed since the last call, for a test of what a device was handed; and
// that test's control, a kernel that cleans nothing.
struct Done {
	std::uint64_t cleaned, flushed;
};
Done done();
void skip_cleans(bool skip);
#endif

// One CMO on the block containing `a`.
[[gnu::always_inline]] inline void cbo_clean(std::uintptr_t a)
{
	asm volatile(".option push\n\t.option arch, +zicbom\n\tcbo.clean (%0)\n\t.option pop"
	             :
	             : "r"(a)
	             : "memory");
}
[[gnu::always_inline]] inline void cbo_flush(std::uintptr_t a)
{
	asm volatile(".option push\n\t.option arch, +zicbom\n\tcbo.flush (%0)\n\t.option pop"
	             :
	             : "r"(a)
	             : "memory");
}
[[gnu::always_inline]] inline void cbo_zero(std::uintptr_t a)
{
	asm volatile(".option push\n\t.option arch, +zicboz\n\tcbo.zero (%0)\n\t.option pop"
	             :
	             : "r"(a)
	             : "memory");
}

} // namespace cache

// The handover for [p, p + n) on this machine (§4.5): `fence w, o` where DMA is coherent; else
// clean every block, then `fence iorw, iorw`.
inline void dma_fence(const void* p, std::size_t n)
{
	if (cache::facts().coherent_dma) {
		dma_fence();
		return;
	}
	cache::clean(p, n);
	io_full_fence();
}

} // namespace kaos::crucible
