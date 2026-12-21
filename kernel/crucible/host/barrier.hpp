// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Crucible-Host's barriers, MMIO accessors and cache maintenance (LLD-01.3 §4.1; LLD-01.8 §5.1):
// C++ atomics in place of the RVWMO sequences, each one event, and cache operations recorded
// rather than performed. Included through kernel/core/crucible/barrier.hpp.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace kaos::crucible {

template <class T>
inline T load_acquire(const T* p)
{
    static_assert(std::is_same_v<T, std::uint32_t> || std::is_same_v<T, std::uint64_t>);
    return std::atomic_ref<T>(*const_cast<T*>(p)).load(std::memory_order_acquire);
}

template <class T>
inline void store_release(T* p, T v)
{
    static_assert(std::is_same_v<T, std::uint32_t> || std::is_same_v<T, std::uint64_t>);
    std::atomic_ref<T>(*p).store(v, std::memory_order_release);
}

inline void full_fence() { std::atomic_thread_fence(std::memory_order_seq_cst); }
inline void acquire_fence() { std::atomic_thread_fence(std::memory_order_acquire); }
inline void release_fence() { std::atomic_thread_fence(std::memory_order_release); }
inline void io_read_fence() { std::atomic_signal_fence(std::memory_order_seq_cst); }
inline void io_full_fence() { std::atomic_thread_fence(std::memory_order_seq_cst); }

namespace cache {

// What the host records in place of each operation (LLD-01.8 §5.1 "Caches"). M2.host's
// recorder and DMA model replace this simple log (build-order D-8).
enum class Op : std::uint8_t { Clean, Flush, ZeroFrame, IcacheLocal, DmaFence };

// A hook the host test installs; null records nothing.
using Hook = void (*)(Op op, std::uintptr_t addr);
void set_hook(Hook h);
void record(Op op, std::uintptr_t addr);

void clean(const void* p, std::size_t n);
void flush(const void* p, std::size_t n);
void zero_frame(void* frame);
const CacheFacts& facts();
void set_facts(const CacheFacts& f);

}  // namespace cache

inline void sync_icache_local() { cache::record(cache::Op::IcacheLocal, 0); }

inline void dma_fence()
{
    std::atomic_thread_fence(std::memory_order_seq_cst);
    cache::record(cache::Op::DmaFence, 0);
}

inline void dma_fence(const void* p, std::size_t n)
{
    if (!cache::facts().coherent_dma)
        cache::clean(p, n);
    dma_fence();
}

// Host devices are memory the test owns: volatile accesses, ordered as on RV64 by fences.
namespace mmio {

template <class T>
inline T read_(const volatile void* a)
{
    const T v = *static_cast<const volatile T*>(a);
    std::atomic_thread_fence(std::memory_order_acquire);
    return v;
}
template <class T>
inline void write_(volatile void* a, T v)
{
    std::atomic_thread_fence(std::memory_order_release);
    *static_cast<volatile T*>(a) = v;
}

inline std::uint8_t read8(const volatile void* a) { return read_<std::uint8_t>(a); }
inline std::uint16_t read16(const volatile void* a) { return read_<std::uint16_t>(a); }
inline std::uint32_t read32(const volatile void* a) { return read_<std::uint32_t>(a); }
inline std::uint64_t read64(const volatile void* a) { return read_<std::uint64_t>(a); }
inline void write8(volatile void* a, std::uint8_t v) { write_(a, v); }
inline void write16(volatile void* a, std::uint16_t v) { write_(a, v); }
inline void write32(volatile void* a, std::uint32_t v) { write_(a, v); }
inline void write64(volatile void* a, std::uint64_t v) { write_(a, v); }
inline std::uint8_t read8_relaxed(const volatile void* a) { return *static_cast<const volatile std::uint8_t*>(a); }
inline std::uint16_t read16_relaxed(const volatile void* a) { return *static_cast<const volatile std::uint16_t*>(a); }
inline std::uint32_t read32_relaxed(const volatile void* a) { return *static_cast<const volatile std::uint32_t*>(a); }
inline std::uint64_t read64_relaxed(const volatile void* a) { return *static_cast<const volatile std::uint64_t*>(a); }
inline void write8_relaxed(volatile void* a, std::uint8_t v) { *static_cast<volatile std::uint8_t*>(a) = v; }
inline void write16_relaxed(volatile void* a, std::uint16_t v) { *static_cast<volatile std::uint16_t*>(a) = v; }
inline void write32_relaxed(volatile void* a, std::uint32_t v) { *static_cast<volatile std::uint32_t*>(a) = v; }
inline void write64_relaxed(volatile void* a, std::uint64_t v) { *static_cast<volatile std::uint64_t*>(a) = v; }

}  // namespace mmio

}  // namespace kaos::crucible
