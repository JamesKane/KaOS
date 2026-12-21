// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel's worlds (LLD-02.8 §5.2): the lib/ algorithms over the hardware's atomics. Each
// operation is one __atomic builtin, which the pinned compiler lowers to one instruction or AMO
// (LLD-01.3 §4.2; check-codegen holds it to that). KernelWorld is sync::World and World32;
// KernelFrameWorld adds the frame world (LLD-02.4 §5.1): records through the frame-table window,
// frames through the direct map.
#pragma once

#include "kmem.hpp"

#include <cstdint>
#include <kaos/memory/frame.hpp>
#include <kaos/sync/world.hpp>

namespace kaos::crucible {

namespace detail {
constexpr int gnu_order(sync::Order o)
{
	switch (o) {
	case sync::Order::relaxed:
		return __ATOMIC_RELAXED;
	case sync::Order::acquire:
		return __ATOMIC_ACQUIRE;
	case sync::Order::release:
		return __ATOMIC_RELEASE;
	case sync::Order::acq_rel:
		return __ATOMIC_ACQ_REL;
	case sync::Order::seq_cst:
		return __ATOMIC_SEQ_CST;
	}
	return __ATOMIC_SEQ_CST;
}
constexpr int load_order(sync::Order o)
{
	return o == sync::Order::relaxed   ? __ATOMIC_RELAXED
	       : o == sync::Order::seq_cst ? __ATOMIC_SEQ_CST
	                                   : __ATOMIC_ACQUIRE;
}
constexpr int store_order(sync::Order o)
{
	return o == sync::Order::relaxed   ? __ATOMIC_RELAXED
	       : o == sync::Order::seq_cst ? __ATOMIC_SEQ_CST
	                                   : __ATOMIC_RELEASE;
}
} // namespace detail

struct KernelWorld {
	using Order = sync::Order;
	static u64 load(const void* p, Order o)
	{
		return __atomic_load_n(static_cast<const u64*>(p), detail::load_order(o));
	}
	static void store(void* p, u64 v, Order o)
	{
		__atomic_store_n(static_cast<u64*>(p), v, detail::store_order(o));
	}
	static u64 fetch_add(void* p, u64 v, Order o)
	{
		return __atomic_fetch_add(static_cast<u64*>(p), v, detail::gnu_order(o));
	}
	static u64 exchange(void* p, u64 v, Order o)
	{
		return __atomic_exchange_n(static_cast<u64*>(p), v, detail::gnu_order(o));
	}
	static u64 fetch_max(void* p, u64 v, Order o)
	{
		return __atomic_fetch_max(static_cast<u64*>(p), v, detail::gnu_order(o));
	}
	static u32 load32(const u32* p, Order o) { return __atomic_load_n(p, detail::load_order(o)); }
	static void store32(u32* p, u32 v, Order o) { __atomic_store_n(p, v, detail::store_order(o)); }
	static u32 fetch_add32(u32* p, u32 v, Order o)
	{
		return __atomic_fetch_add(p, v, detail::gnu_order(o));
	}
	static void fence(Order o) { __atomic_thread_fence(detail::gnu_order(o)); }
	static void lock(void* p)
	{
		while (exchange(p, 1, Order::acquire) != 0) {
			while (load(p, Order::relaxed) != 0) {
			}
		}
	}
	static void unlock(void* p) { store(p, 0, Order::release); }
	static void signal(unsigned) {}
	[[noreturn]] static void assert_failed(const char* file, int line, const char* what)
	{
		kpanic3("assertion failed", file, u64(line), what);
	}
};
static_assert(sync::World32<KernelWorld>);

struct KernelFrameWorld : KernelWorld {
	static mem::Frame* frame(mem::Pfn p)
	{
		return reinterpret_cast<mem::Frame*>(layout::KVA_FRAMES +
		                                     u64(p - g_first_pfn) * sizeof(mem::Frame));
	}
	static u64 node_load(mem::Pfn p, unsigned word)
	{
		return load(frame_word(p, word), Order::relaxed);
	}
	static void node_store(mem::Pfn p, unsigned word, u64 v)
	{
		store(frame_word(p, word), v, Order::relaxed);
	}
	static void zero_frame(mem::Pfn p) { zero_page(phys_to_virt(mem::pa_of(p))); }

  private:
	static u64* frame_word(mem::Pfn p, unsigned word)
	{
		return static_cast<u64*>(phys_to_virt(mem::pa_of(p))) + word;
	}
};
static_assert(mem::FrameWorld<KernelFrameWorld>);

} // namespace kaos::crucible
