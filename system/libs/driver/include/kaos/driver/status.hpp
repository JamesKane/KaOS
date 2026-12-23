// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a call of libdriver answers. The first are the reply tags of every device protocol
// (LLD-05.4 §2), so an answer of a provider's or to a client is one as it is.
#pragma once

#include <kaos/abi/status.h>
#include <kaos/devices/device.h>
#include <kaos/devices/manager.h>

namespace kaos::driver {

enum class Status : uint32_t {
	Ok = KAOS_DEV_DONE,
	BadRequest = KAOS_DEV_BAD_REQUEST,
	NotAllowed = KAOS_DEV_NOT_ALLOWED,
	NotFound = KAOS_DEV_NOT_FOUND,
	Busy = KAOS_DEV_BUSY,
	NoMemory = KAOS_DEV_NO_MEMORY,
	Limit = KAOS_DEV_LIMIT,
	NotReady = KAOS_DEV_NOT_READY,
	Exists = KAOS_DEV_EXISTS,
	Unsupported = KAOS_DEV_UNSUPPORTED,
	WouldBlock = KAOS_DEV_WOULD_BLOCK,
	IoError = KAOS_DEV_IO_ERROR,
	Gone = KAOS_DEV_GONE,
	// These stay in the driver.
	TooSmall = 32, // a window
	NoReach,       // an address that the device cannot use
	TimedOut,      // the device did not do it in time
	BadTree,
};

constexpr Status status_of(uint64_t kernel)
{
	switch (kernel) {
	case KAOS_OK:
		return Status::Ok;
	case KAOS_NO_MEMORY:
		return Status::NoMemory;
	case KAOS_LIMIT:
		return Status::Limit;
	case KAOS_BUSY:
		return Status::Busy;
	case KAOS_NO_RIGHTS:
		return Status::NotAllowed;
	case KAOS_UNSUPPORTED:
		return Status::Unsupported;
	case KAOS_OUT_OF_RANGE:
		return Status::NoReach;
	case KAOS_REVOKED:
	case KAOS_CANCELED:
	case KAOS_DEAD:
		return Status::Gone;
	case KAOS_TIMED_OUT:
		return Status::TimedOut;
	default:
		return Status::BadRequest;
	}
}
// The reason in FAILED (LLD-05.1 §6).
constexpr uint32_t reason_of(Status s)
{
	switch (s) {
	case Status::NotFound:
		return KAOS_WHY_NO_DEVICE;
	case Status::Unsupported:
		return KAOS_WHY_UNSUPPORTED;
	case Status::NoMemory:
	case Status::Limit:
		return KAOS_WHY_NO_MEMORY;
	case Status::TooSmall:
	case Status::BadTree:
		return KAOS_WHY_BAD_TREE;
	default:
		return KAOS_WHY_NO_ANSWER;
	}
}

template <class T> struct Expected {
	Status status = Status::Ok;
	T value{};
	explicit operator bool() const { return status == Status::Ok; }
};

// A mistake in the driver itself. A release build goes on where it does no harm.
inline void wrong(bool is)
{
#ifndef KAOS_DRIVER_RELEASE
	if (is) {
		__builtin_trap();
	}
#endif
}

} // namespace kaos::driver
