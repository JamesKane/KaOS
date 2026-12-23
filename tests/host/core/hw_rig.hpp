// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// ipc_test's rig with a driver: a domain that may have leases, and pages of its own for what the
// calls read and write.
#pragma once

#include "ipc_rig.hpp"

using core::hw::LeaseState;

inline constexpr uint64_t kEvents = 0x20'0000'0000, // out of vm_map's way
    kReq = kEvents + 0x10'0000,                     // an attach request, and after it the addresses
    kVa = 0x4000'0000;
inline constexpr uint64_t kPage = 4096;
inline constexpr uint64_t kMmio = 0x4000'0000; // nothing of the machine's is there
inline constexpr uint64_t kReadWrite = KAOS_PROT_READ | KAOS_PROT_WRITE;

inline UserStep op(uint64_t what, uint64_t h = 0, uint64_t a2 = 0, uint64_t a3 = 0, uint64_t a4 = 0)
{
	return user_call(KAOS_SYS_LEASE, what, h, a2, a3, a4);
}
inline UserStep destroy(uint64_t h)
{
	return user_call(KAOS_SYS_CAP_CLOSE, h, KAOS_CAP_CLOSE_DESTROY);
}

struct HwRig : Rig {
	using Rig::Rig;
	const kaos_wait_event* events = nullptr;
	uint64_t self = 0; // the last driver's own domain

	// A thread in a domain that may mint root leases.
	Party& driver(uint32_t authority = KAOS_AUTH_HARDWARE)
	{
		DomainSlot* d = nullptr;
		m.on_core(0, [&] {
			(void)Threads::domain_create(0, authority, kAll, root, k.koids[0], keep());
			d = &core::object::domain_of(*named(handles.back()));
			events = reinterpret_cast<const kaos_wait_event*>(
			    m.phys(k.map_page(*d, kEvents, sv::ProtR | sv::ProtW) << 12, 4096));
			at_req = reinterpret_cast<kaos_attach_req*>(
			    m.phys(k.map_page(*d, kReq, sv::ProtR | sv::ProtW) << 12, 4096));
		});
		Party& p = party(d);
		self = give(p, d->header, kAll);
		return p;
	}
	uint64_t lease(Party& p) { return run(p, op(KAOS_LEASE_OP_ROOT)).r1; }
	uint64_t window(Party& p, uint64_t l, uint64_t pa, uint64_t pages)
	{
		return run(p, op(KAOS_LEASE_OP_WINDOW, l, pa, pages)).r1;
	}
	Answer map(Party& p, uint64_t w, uint64_t first, uint64_t pages, uint64_t at,
	           uint64_t prot = kReadWrite)
	{
		return run(p, user_call(KAOS_SYS_VM_MAP, self, w, first, pages, at, prot));
	}
	sv::Translation at(Party& p, uint64_t va) { return sv::translate(p.d->space, k.phys, va); }
	// Every page of [va, va + pages) leads to `pa` on: how many do not.
	uint64_t astray(Party& p, uint64_t va, uint64_t pa, uint64_t pages)
	{
		uint64_t n = 0;
		for (uint64_t i = 0; i < pages; i++) {
			const sv::Translation t = at(p, va + i * kPage);
			n += !t.ok || t.pa != pa + i * kPage;
		}
		return n;
	}
	uint64_t mapped(Party& p, uint64_t va, uint64_t pages)
	{
		uint64_t n = 0;
		for (uint64_t i = 0; i < pages; i++) {
			n += at(p, va + i * kPage).ok;
		}
		return n;
	}
	LeaseState state(Party& p, uint64_t l)
	{
		return HostKernel::Hw::state(core::hw::lease_of(*named(l, &p.d->table)));
	}
	uint64_t watching(Party& p, uint64_t source, uint64_t bits)
	{
		const uint64_t w = run(p, user_call(KAOS_SYS_WAITSET_CREATE)).r1;
		return run(p, user_call(KAOS_SYS_WAITSET_WATCH, w, source, bits, 1)).status == KAOS_OK ? w
		                                                                                       : 0;
	}
	// The bits of the one event a set has, or 0.
	uint64_t event(Party& p, uint64_t set)
	{
		const Answer a = run(p, user_call(KAOS_SYS_WAITSET_WAIT, set, kEvents, 8, 1));
		return a.status == KAOS_OK && a.r1 == 1 ? events->bits : 0;
	}
	// ---- Streams: `at_req` is the driver's page of its requests.
	kaos_attach_req* at_req = nullptr;
	static constexpr uint64_t kOut = kReq + 64;
	uint64_t address(uint64_t i) const { return reinterpret_cast<const uint64_t*>(at_req + 2)[i]; }
	Answer attach(Party& p, uint64_t s, uint64_t memory, uint64_t first, uint64_t pages,
	              uint32_t direction = 3, uint64_t out = kOut)
	{
		*at_req = {.memory = memory,
		           .first_page = first,
		           .page_count = pages,
		           .direction = direction,
		           .reserved = 0};
		return run(p, op(KAOS_LEASE_OP_ATTACH, s, kReq, out));
	}
	uint64_t pages_of(Party& p, uint64_t pages, uint64_t flags = 0, uint64_t max = 0)
	{
		return run(p, user_call(KAOS_SYS_MEM_CREATE, pages, flags, max)).r1;
	}
	mem::Pfn frame(Party& p, uint64_t memory, uint64_t page)
	{
		return HostKernel::Vm::page_at(core::vm::memory_of(*named(memory, &p.d->table)), page);
	}
	static uint32_t loans(mem::Pfn p) { return mem::meta<HostKernel::FrameWorld>(p).dma_loans; }
	core::hw::StreamSlot& stream(Party& p, uint64_t s)
	{
		return core::hw::stream_of(*named(s, &p.d->table));
	}
	// The device's bus manager has reset it. The pages that this frees.
	uint64_t stopped(Party& p, uint64_t l, uint64_t device)
	{
		const uint64_t token = run(p, op(KAOS_LEASE_OP_STOP_BEGIN, l, device)).r1;
		const uint64_t n = run(p, op(KAOS_LEASE_OP_STOP_PROVED, l, device, token)).r1;
		reclaim();
		return n;
	}
	void reclaim()
	{
		m.on_core(0, [&] { k.reclaim_all(); });
	}
	void until(uint64_t ns)
	{
		(void)m.run_until([&] { return HostKernel::P::now_ns() > ns; }, 100'000);
		settle();
	}
};
