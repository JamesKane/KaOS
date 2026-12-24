// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a network driver checks of its client (LLD-05.6 §4.1, §4.2), without a system call: who has
// a buffer, and whether a frame may go to the device. One thread.
#pragma once

#include <kaos/devices/network.h>

namespace kaos::driver {

class NetCore
{
  public:
	// Every buffer is the client's.
	void open(uint32_t buffers)
	{
		buffers_ = buffers;
		for (bool& b : mine_) {
			b = false;
		}
	}
	// The client gives it. False: it is none, or it was not the client's to give. The session ends.
	[[nodiscard]] bool take(uint32_t buffer)
	{
		if (buffer >= buffers_) {
			return false;
		}
#ifndef KAOS_NET_FLAW_NO_MAP
		if (mine_[buffer]) {
			return false;
		}
#endif
		mine_[buffer] = true;
		return true;
	}
	void give(uint32_t buffer) { mine_[buffer] = false; }

	// A copy of the slot, which the client can change no more. What it answers is a KAOS_DEV_* tag.
	static uint32_t check(const kaos_net_frame& f, uint32_t offloads, uint32_t mtu)
	{
		constexpr uint32_t kHeader = 14, kTag = 4;
		const uint32_t end = uint32_t{f.offset} + f.length;
		const bool checksum = (f.flags & KAOS_NET_CHECKSUM) != 0;
		bool good = (f.flags & ~uint32_t{KAOS_NET_CHECKSUM}) == 0 && end <= KAOS_NET_BUFFER &&
		            f.length >= KAOS_NET_FRAME_MIN && f.length <= mtu + kHeader + kTag &&
		            f.segment == 0 && f.header == 0 && f.vlan == 0 && f.hash == 0 && f.time_ns == 0;
		// The device adds up from `start` to the end, and writes two bytes.
		const uint32_t at = uint32_t{f.checksum_start} + f.checksum_offset;
#ifdef KAOS_NET_FLAW_CHECKSUM
		const bool inside = true;
#else
		const bool inside = f.checksum_start >= kHeader && at + 2 <= f.length;
#endif
		good = good && (checksum ? (offloads & KAOS_NET_CHECKSUM_OUT) != 0 && inside : at == 0);
		return good ? KAOS_DEV_DONE : KAOS_DEV_BAD_REQUEST;
	}

  private:
	uint32_t buffers_ = 0;
	bool mine_[KAOS_NET_BUFFERS_MAX]{}; // the driver's
};

} // namespace kaos::driver
