// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The Platform on KaOS: the part's lease, and what is made from it. On a host the registers are
// those of the test's board (LLD-12.2 §4.9); all else is the same.
#pragma once

#include <kaos/abi/support.h>
#include <kaos/devices/block.h>
#include <kaos/driver/dma.hpp>
#include <kaos/service/service.hpp>

#if !defined(__riscv)
#include <kaos/syshost/mmio.h>
#endif

namespace kaos::driver {

class SysLine
{
  public:
	SysLine() = default;
	explicit SysLine(kaos_handle_t line) : line_(line) {}
	kaos_handle_t handle() const { return line_; } // a Wait_Set's source: KAOS_WS_FIRED
	// The cause is cleared in the device: more may come.
	void ack() const { (void)service::kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_ACK, line_); }
	void mask(bool on) const
	{
		(void)service::kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_LINE_MASK, line_, on ? 1 : 0);
	}
	void moderate(uint64_t ns) const
	{
		(void)service::kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_LINE_MODERATE, line_, ns);
	}

  private:
	kaos_handle_t line_ = 0;
};

class SysPlatform
{
  public:
	using Line = SysLine;
	static constexpr uint32_t kStreams = 4;

	// The streams of the device block's; the arrays stay the caller's.
	Status open(kaos_handle_t lease, std::span<const kaos_device_range> ranges,
	            std::span<const kaos_device_line> lines,
	            std::span<const kaos_device_stream> streams);

	kaos_handle_t lease() const { return lease_; }
	uint32_t streams() const { return static_cast<uint32_t>(ids_.size()); }
	uint64_t stream_id(uint32_t i) const { return ids_[i].id; }

	Expected<uintptr_t> window(uint32_t range, uint32_t bytes) const;
	Expected<Line> line(uint32_t i) const;
	Expected<DmaRegion> dma(uint32_t stream, DmaKind kind, size_t bytes, DmaLimits limits) const;
	// The device has let go of all of it, and nothing of it is lent.
	static void drop(DmaRegion& m);
	static Status kernel_sync(const DmaRegion& m, Range r, Way way);

	static uint64_t now() { return service::now(*service::self().support); }
	static void sleep_until(uint64_t when) { service::sleep_until(when); }

	template <class W> static W get(const W* at) { return __atomic_load_n(at, __ATOMIC_RELAXED); }
	template <class W> static void put(W* at, W v) { __atomic_store_n(at, v, __ATOMIC_RELAXED); }
#if defined(__riscv)
	template <class W> static W load(uintptr_t at)
	{
		return *reinterpret_cast<const volatile W*>(at);
	}
	template <class W> static void store(uintptr_t at, W v)
	{
		*reinterpret_cast<volatile W*>(at) = v;
	}
	static void after_register() { asm volatile("fence i, ir" : : : "memory"); }
	static void before_register() { asm volatile("fence w, o" : : : "memory"); }
	static void fence_io() { asm volatile("fence iorw, iorw" : : : "memory"); }
	static void fence_memory() { asm volatile("fence rw, rw" : : : "memory"); }
	static void fence_writes() { asm volatile("fence w, w" : : : "memory"); }
	static void fence_reads() { asm volatile("fence r, r" : : : "memory"); }
	static void clean(const void* at)
	{
		asm volatile(".insn i 0x0F, 2, x0, %0, 1" : : "r"(at) : "memory"); // cbo.clean
	}
	static void flush(const void* at)
	{
		asm volatile(".insn i 0x0F, 2, x0, %0, 2" : : "r"(at) : "memory"); // cbo.flush
	}
#else
	template <class W> static W load(uintptr_t at)
	{
		return static_cast<W>(kaos_host_mmio_read(at, sizeof(W)));
	}
	template <class W> static void store(uintptr_t at, W v)
	{
		kaos_host_mmio_write(at, sizeof(W), v);
	}
	static void after_register() { __atomic_thread_fence(__ATOMIC_ACQUIRE); }
	static void before_register() { __atomic_thread_fence(__ATOMIC_RELEASE); }
	static void fence_io() { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
	static void fence_memory() { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
	static void fence_writes() { __atomic_thread_fence(__ATOMIC_RELEASE); }
	static void fence_reads() { __atomic_thread_fence(__ATOMIC_ACQUIRE); }
	static void clean(const void*) {}
	static void flush(const void*) {}
#endif

  private:
	kaos_handle_t lease_ = 0;
	std::span<const kaos_device_range> ranges_;
	std::span<const kaos_device_line> lines_;
	std::span<const kaos_device_stream> ids_;
	kaos_handle_t streams_[kStreams]{};
	bool coherent_[kStreams]{};
};

} // namespace kaos::driver
