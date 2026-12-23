// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The Platform of a test in one process (LLD-05.2 §4.1): registers are calls to model devices, and
// each access to memory for DMA goes past kaos_dma_model, which knows the host address as the
// physical one.
#pragma once

#include <crucible/host/dma_model/dma_model.hpp>
#include <functional>
#include <kaos/driver/dma.hpp>
#include <memory>
#include <string>
#include <vector>

namespace kaos::test {

using namespace kaos::driver;

struct ModelDevice {
	virtual ~ModelDevice() = default;
	virtual uint64_t read(uint32_t offset, uint32_t size) = 0;
	virtual void write(uint32_t offset, uint32_t size, uint64_t value) = 0;
};

struct Model {
	std::vector<ModelDevice*> windows; // the part's ranges
	std::vector<uint32_t> sizes;
	std::vector<std::pair<uint64_t, uint64_t>> reach = {{0x4000'0000, 0x7FFF'FFFF}};
	Upkeep upkeep = Upkeep::None;
	bool uncached = true; // Svpbmt
	crucible::host::DmaModel dma;
	std::function<Status(const DmaRegion&, Range, Way)> sync; // the kernel's
	std::string trace;                                        // what the driver did, in order
	uint64_t time = 1'000'000;
	std::function<void()> tick;   // as the time goes on
	std::function<void()> looked; // after each store to shared memory: a device may be looking
	std::vector<bool> raised = std::vector<bool>(8);

	struct Memory {
		std::unique_ptr<std::byte[]> raw;
		DmaRegion region;
		std::vector<uint64_t> table;
	};
	std::vector<std::unique_ptr<Memory>> memories;
	uint32_t next_page = 0;

	// A device's side: by the address that it was given.
	std::byte* at(uint64_t device) const
	{
		for (const auto& m : memories) {
			for (size_t i = 0; i < m->table.size(); i++) {
				if (device - m->table[i] < kPageBytes) {
					return m->region.data + i * kPageBytes + (device - m->table[i]);
				}
			}
		}
		return nullptr;
	}
	template <class T> T device_read(uint64_t device)
	{
		T v{};
		std::byte* const p = at(device);
		if (p != nullptr) {
			dma.device_read(reinterpret_cast<uint64_t>(p), sizeof v);
			__builtin_memcpy(&v, p, sizeof v);
		}
		lost += p == nullptr;
		return v;
	}
	template <class T> void device_write(uint64_t device, const T& v)
	{
		std::byte* const p = at(device);
		if (p != nullptr) {
			dma.device_write(reinterpret_cast<uint64_t>(p), sizeof v);
			__builtin_memcpy(p, &v, sizeof v);
		}
		lost += p == nullptr;
	}
	uint32_t lost = 0; // accesses to nothing
};

class ModelPlatform
{
  public:
	static inline Model* g = nullptr;
	static constexpr uint64_t kWindows = uint64_t{1} << 40;

	struct Line {
		uint32_t n = 0;
		void ack() const { g->raised[n] = false; }
		void mask(bool) const {}
		void moderate(uint64_t) const {}
	};

	static Expected<uintptr_t> window(uint32_t i, uint32_t bytes)
	{
		return i >= g->windows.size() ? Expected<uintptr_t>{Status::NotFound, 0}
		       : bytes > g->sizes[i]  ? Expected<uintptr_t>{Status::TooSmall, 0}
		                              : Expected<uintptr_t>{Status::Ok, kWindows * (i + 1)};
	}
	static Expected<Line> line(uint32_t i) { return {Status::Ok, {i}}; }
	template <class W> static W load(uintptr_t at)
	{
		g->trace += "L" + std::to_string(sizeof(W)) + " ";
		return W(g->windows[at / kWindows - 1]->read(uint32_t(at % kWindows), sizeof(W)));
	}
	template <class W> static void store(uintptr_t at, W v)
	{
		g->trace += "S" + std::to_string(sizeof(W)) + " ";
		g->windows[at / kWindows - 1]->write(uint32_t(at % kWindows), sizeof(W), v);
	}

	static Expected<DmaRegion> dma(uint32_t, DmaKind kind, size_t bytes, DmaLimits limits)
	{
		const bool shared = kind == DmaKind::Shared;
		if (shared && g->upkeep != Upkeep::None && !g->uncached) {
			return {Status::Unsupported, {}};
		}
		auto m = std::make_unique<Model::Memory>();
		const size_t pages = (bytes + kPageBytes - 1) / kPageBytes;
		m->raw = std::make_unique<std::byte[]>((pages + 1) * kPageBytes);
		// Each window's pages in turn, so that the bus shows; or a run of the last one.
		uint64_t run = 0;
		for (size_t i = 0; i < pages; i++) {
			const auto& [lo, hi] =
			    g->reach[limits.run > kPageBytes ? g->reach.size() - 1
				                                 : g->next_page % g->reach.size()];
			const uint64_t at = lo + uint64_t{g->next_page++} * 2 * kPageBytes;
			run = i == 0 ? at : run + kPageBytes;
			m->table.push_back(limits.run > kPageBytes ? run : at);
			(void)hi;
		}
		const auto raw = reinterpret_cast<uintptr_t>(m->raw.get());
		m->region.data = m->raw.get() + (kPageBytes - raw % kPageBytes) % kPageBytes;
		m->region.size = pages * kPageBytes;
		m->region.kind = kind;
		m->region.upkeep = shared ? Upkeep::None : g->upkeep;
		m->region.addresses = m->table.data();
		if (!shared && g->upkeep != Upkeep::None) {
			g->dma.declare_noncoherent(reinterpret_cast<uint64_t>(m->region.data), m->region.size);
		}
		const DmaRegion r = m->region;
		g->memories.push_back(std::move(m));
		const Status s = usable(r, limits);
		return {s, s == Status::Ok ? r : DmaRegion{}};
	}
	static Status kernel_sync(const DmaRegion& m, Range r, Way way)
	{
		return g->sync ? g->sync(m, r, way) : Status::Unsupported;
	}

	static void after_register() { g->trace += "i,ir "; }
	static void before_register() { g->trace += "w,o "; }
	static void fence_io()
	{
		g->trace += "io ";
		g->dma.dma_fence();
	}
	static void fence_memory() { g->trace += "rw,rw "; }
	static void fence_writes() { g->trace += "w,w "; }
	static void fence_reads() { g->trace += "r,r "; }
	static void clean(const void* p) { g->dma.cbo_clean(reinterpret_cast<uint64_t>(p), 64); }
	static void flush(const void* p)
	{
#ifdef KAOS_DRIVER_FLAW_INVAL
		g->dma.cbo_inval(reinterpret_cast<uint64_t>(p), 64);
#else
		g->dma.cbo_flush(reinterpret_cast<uint64_t>(p), 64);
#endif
	}
	template <class W> static W get(const W* at) { return __atomic_load_n(at, __ATOMIC_ACQUIRE); }
	template <class W> static void put(W* at, W v)
	{
		__atomic_store_n(at, v, __ATOMIC_RELEASE);
		if (g->looked) {
			g->looked();
		}
	}

	static uint64_t now() { return g->time += 100; } // a look takes its time
	static void sleep_until(uint64_t when)
	{
		g->time = when;
		if (g->tick) {
			g->tick();
		}
	}
};
static_assert(Platform<ModelPlatform>);

} // namespace kaos::test
