// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The one seam between a driver and its hardware (LLD-05.2 §4.1): registers, lines, memory for DMA
// and time. SysPlatform is the machine's; a test has a model.
#pragma once

#include <concepts>
#include <cstddef>
#include <kaos/abi/types.h>
#include <kaos/driver/status.hpp>

namespace kaos::driver {

enum class DmaKind : uint8_t {
	Shared, // the CPU and the device use it at the same time: uncached if they do not see each
	        // other
	Buffer, // in turn: cached, and lent
};
struct DmaLimits {
	uint64_t highest = ~uint64_t{0}; // the device's own, within the reach of its bus
	uint32_t align = 0, run = 0;     // bytes: of the first, and in one piece
};
struct Range {
	size_t offset = 0, length = 0;
};

// Who does the cache operations of a stream: nobody has to, this program, or the kernel.
enum class Upkeep : uint8_t { None, User, Kernel };
enum class Way : uint8_t { BeforeRead, BeforeWrite, AfterWrite }; // the device's

inline constexpr size_t kPageBytes = 4096, kAttachPages = 512;

// Memory that a device may use. A driver never computes a device address.
struct DmaRegion {
	std::byte* data = nullptr;
	size_t size = 0;
	DmaKind kind = DmaKind::Shared;
	Upkeep upkeep = Upkeep::None;
	uint32_t block = 64;                   // of the cache
	const uint64_t* addresses = nullptr;   // one a page
	const uint64_t* attachments = nullptr; // one for each kAttachPages
	kaos_handle_t memory = 0, stream = 0;

	uint64_t device(size_t offset) const
	{
		return addresses[offset / kPageBytes] + offset % kPageBytes;
	}
	// `f(device address, offset, length)` for each run that is in one piece.
	template <class F> void runs(size_t offset, size_t length, F&& f) const
	{
		while (length != 0) {
			const uint64_t at = device(offset);
			size_t n = kPageBytes - offset % kPageBytes;
			while (n < length && device(offset + n) == at + n) {
				n += kPageBytes;
			}
			n = n < length ? n : length;
			f(at, offset, n);
			offset += n;
			length -= n;
		}
	}
};

template <class P>
concept Platform = requires(P p, uintptr_t at, uint64_t v, const DmaRegion& m, Range r) {
	{
		p.window(uint32_t{} /* of the part's ranges */, uint32_t{} /* bytes at least */)
	} -> std::same_as<Expected<uintptr_t>>;
	{ P::template load<uint32_t>(at) } -> std::same_as<uint32_t>; // one access: 1, 2, 4 or 8 bytes
	P::template store<uint32_t>(at, uint32_t{});
	{ p.line(uint32_t{}) } -> std::same_as<Expected<typename P::Line>>;
	{
		p.dma(uint32_t{} /* the part's stream */, DmaKind{}, size_t{}, DmaLimits{})
	} -> std::same_as<Expected<DmaRegion>>;
	P::after_register();  // fence i, ir
	P::before_register(); // fence w, o
	P::fence_io();        // fence iorw, iorw
	P::fence_memory();    // fence rw, rw
	P::fence_writes();    // fence w, w
	P::fence_reads();     // fence r, r
	P::clean(nullptr);    // the cache block at an address
	P::flush(nullptr);
	{ P::template get<uint32_t>(nullptr) } -> std::same_as<uint32_t>; // shared memory
	P::template put<uint32_t>(nullptr, uint32_t{});
	{ P::kernel_sync(m, r, Way{}) } -> std::same_as<Status>;
	{ P::now() } -> std::same_as<uint64_t>;
	P::sleep_until(v);
};

inline constexpr uint64_t kSpinMax = 20'000, kPollStep = 50'000, kPollStepMax = 1'000'000;

// Every wait for hardware has an end. True: `condition` came, looked at once more after the end.
template <class P, class F> bool poll_until(F&& condition, uint64_t deadline)
{
	const uint64_t begin = P::now();
	for (uint64_t step = kPollStep;;) {
		if (condition()) {
			return true;
		}
		const uint64_t t = P::now();
		if (t >= deadline) {
			return condition();
		}
		if (t - begin >= kSpinMax) {
			P::sleep_until(t + step < deadline ? t + step : deadline);
			step = step * 2 < kPollStepMax ? step * 2 : kPollStepMax;
		}
	}
}

} // namespace kaos::driver
