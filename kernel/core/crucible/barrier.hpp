// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Crucible's barriers, MMIO accessors and cache maintenance (LLD-01.3 §4.1, §4.3, §4.5, §5):
// the portable interface. Each Crucible defines these inline (crucible/rv64/barrier.hpp: the
// RVWMO sequences; crucible/host/barrier.hpp: C++ atomics and a recorder):
//
//   namespace kaos::crucible {
//   template <class T> T load_acquire(const T* p);         // T: uint32_t or uint64_t
//   template <class T> void store_release(T* p, T v);
//   void full_fence();     void acquire_fence();   void release_fence();
//   void dma_fence();                                // coherent handover: memory before device
//   void dma_fence(const void* p, std::size_t n);    // the same for [p, p + n) on this machine:
//                                                    // cleaned first where DMA is not coherent
//   void io_read_fence();  void io_full_fence();
//   void sync_icache_local();
//   namespace mmio {                                 // u8/u16/u32/u64: read8 ... write64
//       std::uint32_t read32(const volatile void* a);           // then memory reads
//       void write32(volatile void* a, std::uint32_t v);        // after memory writes
//       std::uint32_t read32_relaxed(const volatile void* a);   // device order only
//       void write32_relaxed(volatile void* a, std::uint32_t v);
//   }
//   namespace cache {
//       void clean(const void* p, std::size_t n);    // cbo.clean over the blocks of [p, p + n)
//       void flush(const void* p, std::size_t n);    // cbo.flush; never an invalidate (§4.5)
//       void zero_frame(void* frame);                // one 4 KiB frame (K.43, §4.6)
//       const CacheFacts& facts();
//       void set_facts(const CacheFacts& f);         // the boot probe's result (§4.7)
//   }
//   }
//
// Every primitive is also a compiler barrier.
#pragma once

#include <cstddef>
#include <cstdint>

namespace kaos::crucible {

// LLD-01.3 §3: the machine's cache facts, filled at boot (LLD-01.6, then the §4.7 probe).
struct CacheFacts {
	std::uint16_t cbom_block = 0;  // 0 = no Zicbom usable in S-mode
	std::uint16_t cboz_block = 0;  // 0 = no Zicboz usable in S-mode
	bool user_clean_flush = false; // senvcfg.CBCFE took effect
	bool user_zero = false;        // senvcfg.CBZE took effect
	bool svpbmt = false;           // PBMT bits accepted
	bool coherent_dma = true;      // the devicetree's dma-coherent / dma-noncoherent

	bool operator==(const CacheFacts&) const = default;
};

} // namespace kaos::crucible

#include "arch.hpp"
#include KAOS_CRUCIBLE_INCLUDE(barrier.hpp)
