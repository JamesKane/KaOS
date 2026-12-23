// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the tests that drive a device share: leases and what is made from one, a device's registers,
// and a wait for its events.
#pragma once

#include "p1.hpp"

#include <kaos/abi/hw.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>

namespace p1 {

inline constexpr u64 kMs = 1'000'000;

inline kaos_sysret op(u64 what, u64 h = 0, u64 a2 = 0, u64 a3 = 0, u64 a4 = 0, u64 a5 = 0)
{
	return call(KAOS_SYS_LEASE, what, h, a2, a3, a4, a5);
}
inline kaos_handle_t made(const kaos_sysret& r, const char* what)
{
	if (r.status != KAOS_OK) {
		give_up(what);
	}
	return r.r1;
}
inline void is(const kaos_sysret& r, u64 want, const char* what)
{
	check(r.status == want, what);
}
inline kaos_handle_t root()
{
	return made(op(KAOS_LEASE_OP_ROOT), "a root lease");
}
inline u64 window(kaos_handle_t lease, u64 pa, u64 pages)
{
	const kaos_handle_t w = made(op(KAOS_LEASE_OP_WINDOW, lease, pa, pages), "a window");
	const u64 va = map(w, 0, pages, kReadWrite);
	if (va == 0) {
		give_up("a window cannot be mapped");
	}
	close(w); // its mapping keeps it
	return va;
}

// A spec of nothing, to add to.
inline kaos_lease_spec no_spec()
{
	kaos_lease_spec s{};
	s.bus_lo = 1;
	return s;
}

// A set with one source.
struct Watch {
	kaos_handle_t set;
	Watch(kaos_handle_t source, u64 bits) : set(made(call(KAOS_SYS_WAITSET_CREATE), "a wait set"))
	{
		is(call(KAOS_SYS_WAITSET_WATCH, set, source, bits, 1), KAOS_OK, "a watch");
	}
	Watch(const Watch&) = delete;
	Watch& operator=(const Watch&) = delete;
	~Watch() { close(set); }
	bool told(u64 bits, u64 ns) const // of these, whatever comes before
	{
		u64 got = 0;
		while ((got & bits) == 0) {
			const u64 more = next(ns);
			if (more == 0) {
				return false;
			}
			got |= more;
		}
		return true;
	}
	// The next event's bits, 0 if there is none within `ns` (0: none now).
	u64 next(u64 ns, u64* stamp = nullptr) const
	{
		kaos_wait_event e{};
		const kaos_sysret r = call(KAOS_SYS_WAITSET_WAIT, set, reinterpret_cast<u64>(&e), 1,
		                           ns == 0 ? 1 : now_ns() + ns);
		if (stamp != nullptr) {
			*stamp = e.timestamp_ns;
		}
		return r.status == KAOS_OK ? e.bits : 0;
	}
	static u64 now_ns() { return now() * (1'000'000'000 / g_support->timebase_hz); }
};

#if defined(__riscv) // the host has no device to load from (LLD-12.2 §4.9)
inline u32 load(u64 va)
{
	const u32 v = *reinterpret_cast<const volatile u32*>(va);
	asm volatile("fence i, iorw" : : : "memory");
	return v;
}
inline void store(u64 va, u32 v)
{
	asm volatile("fence iorw, o" : : : "memory");
	*reinterpret_cast<volatile u32*>(va) = v;
	asm volatile("fence o, iorw" : : : "memory");
}
#endif
// This domain's frames once the reclaim thread has given back what it is going to: the same count
// for 20 ms.
inline u64 settled()
{
	u64 frames = frames_used();
	for (u64 since = Watch::now_ns(); Watch::now_ns() - since < 20 * kMs; yield()) {
		if (const u64 now = frames_used(); now != frames) {
			frames = now;
			since = Watch::now_ns();
		}
	}
	return frames;
}

} // namespace p1
