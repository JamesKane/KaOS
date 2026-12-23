// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors

#include "kaos_layer/barrier.h"

#include "hdr/errno_macros.h"
#include "hdr/pthread_macros.h"

namespace LIBC_NAMESPACE_DECL {

int Barrier::init(Barrier* barrier, const pthread_barrierattr_t* /*attributes*/, unsigned count)
{
	if (count == 0) {
		return EINVAL;
	}
	barrier->fCount = count;
	barrier->fArrivals.store(0, cpp::MemoryOrder::RELAXED);
	barrier->fEnded.store(0, cpp::MemoryOrder::RELAXED);
	barrier->fInside.store(0, cpp::MemoryOrder::RELAXED);
	return 0;
}

int Barrier::wait()
{
	fInside.fetch_add(1, cpp::MemoryOrder::RELAXED);
	// Arrivals are numbered, and each `count` of them make a round. POSIX lets more than `count`
	// threads use a barrier, so a thread may arrive for the next round while this one ends: its
	// number says which it belongs to, where a count that is reset could not.
	uint64_t arrival = fArrivals.fetch_add(1, cpp::MemoryOrder::ACQ_REL);
	auto round = static_cast<uint32_t>(arrival / fCount);
	int result = 0;
	if (arrival % fCount == fCount - 1) {
		fEnded.fetch_add(1, cpp::MemoryOrder::RELEASE);
		fEnded.notify_all();
		result = PTHREAD_BARRIER_SERIAL_THREAD;
	} else {
		for (;;) {
			uint32_t ended = fEnded.load(cpp::MemoryOrder::ACQUIRE);
			if (static_cast<int32_t>(ended - round) > 0) {
				break;
			}
			fEnded.wait(ended);
		}
	}
	// The last touch: after it the barrier's memory may be gone, so the wake names an address only.
	if (fInside.fetch_sub(1, cpp::MemoryOrder::RELEASE) == 1) {
		fInside.notify_all();
	}
	return result;
}

int Barrier::destroy(Barrier* barrier)
{
	// POSIX lets the thread that got the serial value destroy the barrier at once, while others
	// are still leaving wait().
	for (;;) {
		uint32_t inside = barrier->fInside.load(cpp::MemoryOrder::ACQUIRE);
		if (inside == 0) {
			return 0;
		}
		barrier->fInside.wait(inside);
	}
}

} // namespace LIBC_NAMESPACE_DECL
