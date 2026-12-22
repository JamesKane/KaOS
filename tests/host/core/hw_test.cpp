// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Leases, windows, lines and streams on Crucible-Host (LLD-02.6 §8), on ipc_test's rig: threads in
// domains of their own, one call at a time. Every case ends with every slot and frame back.
#include "ipc_rig.hpp"

namespace {

using core::hw::LeaseState;

constexpr uint64_t kEvents = 0x20'0000'0000, // out of vm_map's way
    kReq = kEvents + 0x10'0000,              // an attach request, and after it the addresses
    kVa = 0x4000'0000;
constexpr uint64_t kPage = 4096;
constexpr uint64_t kMmio = 0x4000'0000; // nothing of the machine's is there
constexpr uint64_t kReadWrite = KAOS_PROT_READ | KAOS_PROT_WRITE;

UserStep op(uint64_t what, uint64_t h = 0, uint64_t a2 = 0, uint64_t a3 = 0, uint64_t a4 = 0)
{
	return user_call(KAOS_SYS_LEASE, what, h, a2, a3, a4);
}
UserStep destroy(uint64_t h)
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

} // namespace

// §6's rows, and what a root lease does not cover (§4.1).
KAOS_HOST_TEST(hw, root_refusals, MachineBuilder::qemu_virt().cores(1))
{
	HwRig r(m);
	Party& plain = r.party();
	CHECK(r.run(plain, op(KAOS_LEASE_OP_ROOT)).status == KAOS_NO_RIGHTS);
	Party& p = r.driver();
	const auto is = [&](UserStep step, uint64_t want, const char* what) {
		const Answer a = r.run(p, step);
		CHECK_MSG(a.status == want && (want == KAOS_OK || a.r1 == 0), what);
		return a.r1;
	};
	const uint64_t l = r.lease(p);
	const Answer i = r.run(p, user_call(KAOS_SYS_CAP_INFO, l));
	CHECK(i.status == KAOS_OK && i.r1 == KAOS_KIND_LEASE && i.r2 == HostKernel::Hw::kLeaseRights);
	const auto win = [&](uint64_t pa, uint64_t pages, uint64_t flags = 0) {
		return op(KAOS_LEASE_OP_WINDOW, l, pa, pages, flags);
	};
	const host::Bank& ram = m.config().ram.front();
	is(win(ram.base, 1), KAOS_NO_RIGHTS, "RAM");
	is(win(ram.base + ram.bytes - kPage, 2), KAOS_NO_RIGHTS, "RAM's last page and the next");
	is(win(ram.base - kPage, 2), KAOS_NO_RIGHTS, "RAM's first page and the one before");
	is(win(r.k.kernel_owned, 1), KAOS_NO_RIGHTS, "the kernel's own registers");
	is(win(r.k.kernel_owned - kPage, 3), KAOS_NO_RIGHTS, "a range around them");
	is(win(kMmio + 8, 1), KAOS_INVALID, "a crooked base");
	is(win(kMmio, 0), KAOS_INVALID, "no pages");
	is(win(uint64_t{1} << 40, (uint64_t{1} << 18) + 1), KAOS_INVALID, "too many pages");
	is(win((uint64_t{1} << 56) - kPage, 2), KAOS_INVALID, "past the last address");
	is(win(~uint64_t{0} - kPage + 1, 1), KAOS_INVALID, "an address that is none");
	is(win(kMmio, 1, 2), KAOS_INVALID, "a flag that is none");
	is(win(kMmio, 1, KAOS_LEASE_WINDOW_WC), KAOS_UNSUPPORTED, "write combining");
	const uint64_t w = is(win(r.k.kernel_owned + kPage, 1), KAOS_OK, "the page after");
	const uint64_t n = is(op(KAOS_LEASE_OP_LINE, l, 7), KAOS_OK, "a line");
	is(op(KAOS_LEASE_OP_LINE, l, 0), KAOS_INVALID, "source 0");
	is(op(KAOS_LEASE_OP_LINE, l, HostKernel::kSources + 1), KAOS_INVALID, "no such source");
	is(op(KAOS_LEASE_OP_LINE, l, uint64_t{1} << 32 | 9), KAOS_INVALID, "nor in 64 bits");
	is(op(KAOS_LEASE_OP_LINE, w, 8), KAOS_BAD_HANDLE, "a line from a window");
	is(op(KAOS_LEASE_OP_ACK, l), KAOS_BAD_HANDLE, "an ACK of a lease");
	const uint64_t weak = r.give(p, *r.named(l, &p.d->table), KAOS_RIGHT_INSPECT);
	for (const uint64_t what : {KAOS_LEASE_OP_WINDOW, KAOS_LEASE_OP_LINE, KAOS_LEASE_OP_DONE,
	                            KAOS_LEASE_OP_END, KAOS_LEASE_OP_DESTROY_DERIVED}) {
		is(op(what, weak, 1, 1), KAOS_NO_RIGHTS, "an operation without its right");
	}
	const uint64_t weak_n = r.give(p, *r.named(n, &p.d->table), KAOS_RIGHT_GRANT);
	is(op(KAOS_LEASE_OP_ACK, weak_n), KAOS_NO_RIGHTS, "an ACK without the right");
	is(op(KAOS_LEASE_OP_INFO, weak_n), KAOS_NO_RIGHTS, "an INFO without the right");
	is(op(KAOS_LEASE_OP_DIVIDE, l), KAOS_UNSUPPORTED, "an operation of P2");
	is(op(77, l), KAOS_UNSUPPORTED, "one that is none");
	is(op(KAOS_LEASE_OP_PLATFORM, l, kEvents), KAOS_OK, "the platform");
	is(op(KAOS_LEASE_OP_PLATFORM, l, 8), KAOS_BAD_ADDRESS, "to nowhere");
	// What is not the lease's own.
	const uint64_t l2 = r.lease(p);
	is(op(KAOS_LEASE_OP_DESTROY_DERIVED, l2, w), KAOS_INVALID, "another lease's window");
	is(op(KAOS_LEASE_OP_DESTROY_DERIVED, l, l2), KAOS_BAD_HANDLE, "a lease is not derived");
	is(op(KAOS_LEASE_OP_DESTROY_DERIVED, l, w), KAOS_OK, "its own");
	is(op(KAOS_LEASE_OP_DESTROY_DERIVED, l, n), KAOS_OK, "and its line");
	is(op(KAOS_LEASE_OP_ACK, n), KAOS_REVOKED, "which is gone");
	CHECK(r.all_back());
}

// §4.4: every entry is there when vm_map returns, in leaves as large as fit, and leads where the
// window does, whatever is unmapped or cut later.
KAOS_HOST_TEST(hw, window_eager, MachineBuilder::qemu_virt().cores(1))
{
	HwRig r(m);
	Party& p = r.driver();
	const uint64_t l = r.lease(p);
	const uint64_t pa = kMmio + 3 * kPage, pages = 2000; // four tables' worth, none whole at first
	const uint64_t w = r.window(p, l, pa, pages);
	const Answer a = r.map(p, w, 0, pages, 0);
	REQUIRE(a.status == KAOS_OK);
	CHECK_MSG(r.astray(p, a.r1, pa, pages) == 0, "a page of a window was not mapped");
	CHECK_MSG(r.at(p, a.r1 + 600 * kPage).level == 1, "no large leaf where one fits");
	CHECK(r.at(p, a.r1).level == 0);
	// At an address that does not match: small leaves, from the middle of the window.
	const Answer b = r.map(p, w, 509, 600, kVa + kPage, kReadWrite | KAOS_MAP_FIXED);
	CHECK(b.status == KAOS_OK && b.r1 == kVa + kPage);
	CHECK(r.astray(p, b.r1, pa + 509 * kPage, 600) == 0);
	// More than one step's.
	const uint64_t big = r.window(p, l, uint64_t{1} << 40, uint64_t{1} << 18);
	const Answer c = r.map(p, big, 0, uint64_t{1} << 18, 0);
	CHECK(c.status == KAOS_OK);
	for (uint64_t i = 0; i < uint64_t{1} << 18; i += 512) {
		const sv::Translation t = r.at(p, c.r1 + i * kPage);
		CHECK(t.ok && t.level == 1 && t.pa == (uint64_t{1} << 40) + i * kPage);
	}
	// A hole in a large leaf, and a page of one made read-only.
	const uint64_t hole = a.r1 + 700 * kPage;
	CHECK(r.run(p, user_call(KAOS_SYS_VM_UNMAP, r.self, hole, 2)).status == KAOS_OK);
	CHECK(r.mapped(p, hole, 2) == 0 && r.astray(p, a.r1, pa, 700) == 0);
	CHECK(r.astray(p, hole + 2 * kPage, pa + 702 * kPage, pages - 702) == 0);
	CHECK(r.run(p, user_call(KAOS_SYS_VM_PROTECT, r.self, a.r1 + 1200 * kPage, 1, KAOS_PROT_READ))
	          .status == KAOS_OK);
	CHECK((r.at(p, a.r1 + 1200 * kPage).pte & crucible::PTE_W) == 0);
	CHECK(r.astray(p, hole + 2 * kPage, pa + 702 * kPage, pages - 702) == 0);
	// Refusals.
	const auto is = [&](Answer got, uint64_t want, const char* what) {
		CHECK_MSG(got.status == want, what);
	};
	is(r.map(p, w, 0, pages + 1, 0), KAOS_OUT_OF_RANGE, "past the window");
	is(r.map(p, w, pages, 1, 0), KAOS_OUT_OF_RANGE, "after the window");
	is(r.map(p, w, 0, 1, 0, uint64_t{KAOS_PROT_READ} | KAOS_PROT_EXEC), KAOS_INVALID,
	   "code in a window");
	const uint64_t ro = r.give(p, *r.named(w, &p.d->table), KAOS_RIGHT_MAP_READ);
	is(r.map(p, ro, 0, 1, 0), KAOS_NO_RIGHTS, "a write without the right");
	const Answer d = r.map(p, ro, 0, 1, 0, KAOS_PROT_READ);
	CHECK(d.status == KAOS_OK);
	is(r.run(p, user_call(KAOS_SYS_VM_PROTECT, r.self, d.r1, 1, kReadWrite)), KAOS_NO_RIGHTS,
	   "a write by vm_protect");
	// The window's end takes every one of them away, and the addresses stay used.
	CHECK(r.run(p, destroy(w)).status == KAOS_NO_RIGHTS); // the lease's to end
	CHECK(r.run(p, op(KAOS_LEASE_OP_DESTROY_DERIVED, l, w)).status == KAOS_OK);
	r.reclaim();
	CHECK_MSG(r.mapped(p, a.r1, pages) == 0 && r.mapped(p, b.r1, 600) == 0 &&
	              r.mapped(p, d.r1, 1) == 0,
	          "a page is mapped after its window's end");
	CHECK(r.k.slots_out(obj::Kind::window) == 1); // the big one: the records keep no other
	CHECK(HostKernel::Vm::fault(*p.d, a.r1, crucible::Access::Read) == core::vm::Fault::Unmapped);
	is(r.map(p, big, 0, 1, a.r1, kReadWrite | KAOS_MAP_FIXED), KAOS_CONFLICT, "an address in use");
	CHECK(r.run(p, user_call(KAOS_SYS_VM_UNMAP, r.self, a.r1, pages)).status == KAOS_OK);
	is(r.map(p, big, 0, 1, a.r1, kReadWrite | KAOS_MAP_FIXED), KAOS_OK, "free once unmapped");
	CHECK(r.all_back());
}

// Device memory: PBMT_IO where the hart has Svpbmt, else what the platform says of the address.
KAOS_HOST_TEST(hw, window_attr, MachineBuilder::qemu_virt().cores(1))
{
	HwRig r(m);
	Party& p = r.driver();
	const uint64_t w = r.window(p, r.lease(p), kMmio, 2);
	const Answer a = r.map(p, w, 0, 1, 0);
	r.k.svpbmt = true;
	const Answer b = r.map(p, w, 1, 1, 0);
	CHECK(a.status == KAOS_OK && b.status == KAOS_OK);
	CHECK((r.at(p, a.r1).pte >> sv::PTE_PBMT_SHIFT & 3) == 0);
	CHECK((r.at(p, b.r1).pte >> sv::PTE_PBMT_SHIFT & 3) == sv::PBMT_IO);
	CHECK(r.all_back());
}

// No memory for a table: the call says so, and leaves nothing.
KAOS_HOST_TEST(hw, window_no_memory, MachineBuilder::qemu_virt().cores(1))
{
	HwRig r(m);
	Party& p = r.driver();
	const uint64_t w = r.window(p, r.lease(p), kMmio + kPage, 3000);
	(void)r.map(p, w, 0, 1, 0); // the records' own pages
	for (long n = 0; n < 6; n++) {
		r.k.refuse_after = n;
		const Answer a = r.map(p, w, 0, 3000, kVa + 2 * kPage, kReadWrite | KAOS_MAP_FIXED);
		r.k.refuse_after = -1;
		CHECK(a.status == KAOS_NO_MEMORY || a.status == KAOS_OK);
		CHECK(r.mapped(p, kVa, 3010) == (a.status == KAOS_OK ? 3000 : 0));
		if (a.status == KAOS_OK) {
			CHECK(r.run(p, user_call(KAOS_SYS_VM_UNMAP, r.self, kVa + 2 * kPage, 3000)).status ==
			      KAOS_OK);
		}
	}
	CHECK(r.all_back());
}

// §4.5: a level line from its rise to its ACK, and what a second rise in between does.
KAOS_HOST_TEST(hw, line_plic, MachineBuilder::qemu_virt().cores(1))
{
	HwRig r(m);
	Party& p = r.driver();
	const uint64_t n = r.run(p, op(KAOS_LEASE_OP_LINE, r.lease(p), 10)).r1;
	const uint64_t w = r.watching(p, n, KAOS_WS_FIRED);
	CHECK(r.event(p, w) == 0);
	const uint64_t before = HostKernel::P::now_ns();
	m.intc().raise_wired(10, true);
	r.until(before + 1'000'000);
	CHECK(r.event(p, w) == KAOS_WS_FIRED && r.events->kind == KAOS_KIND_LINE);
	const uint64_t stamp = r.events->timestamp_ns;
	CHECK(stamp >= before && stamp <= HostKernel::P::now_ns());
	Answer i = r.run(p, op(KAOS_LEASE_OP_INFO, n));
	CHECK(i.status == KAOS_OK && i.r1 == stamp && i.r2 == 1 && i.r3 == 10);
	r.until(HostKernel::P::now_ns() + 1'000'000);
	CHECK_MSG(r.event(p, w) == 0, "a line fired again before its ACK");
	// Still up: the ACK brings it back at once.
	CHECK(r.run(p, op(KAOS_LEASE_OP_ACK, n)).status == KAOS_OK);
	r.until(HostKernel::P::now_ns() + 1'000'000);
	CHECK(r.event(p, w) == KAOS_WS_FIRED);
	m.intc().lower_wired(10);
	CHECK(r.run(p, op(KAOS_LEASE_OP_ACK, n)).status == KAOS_OK);
	CHECK(r.run(p, op(KAOS_LEASE_OP_ACK, n)).status == KAOS_OK); // of nothing
	r.until(HostKernel::P::now_ns() + 1'000'000);
	CHECK(r.event(p, w) == 0);
	i = r.run(p, op(KAOS_LEASE_OP_INFO, n));
	CHECK(i.r2 == 2 && i.r1 > stamp);
	// A late watcher sees what has not been taken back.
	m.intc().raise_wired(10, true);
	r.until(HostKernel::P::now_ns() + 1'000'000);
	CHECK(r.event(p, r.watching(p, n, KAOS_WS_FIRED)) == KAOS_WS_FIRED);
	m.intc().lower_wired(10);
	CHECK(m.check_lines().empty());
	CHECK(r.all_back());
}

// One Line a source, until its teardown is over.
KAOS_HOST_TEST(hw, line_one_holder, MachineBuilder::qemu_virt().cores(1))
{
	HwRig r(m);
	Party& p = r.driver();
	const uint64_t l = r.lease(p), l2 = r.lease(p);
	const uint64_t n = r.run(p, op(KAOS_LEASE_OP_LINE, l, 5)).r1;
	CHECK(r.run(p, op(KAOS_LEASE_OP_LINE, l, 5)).status == KAOS_BUSY);
	CHECK(r.run(p, op(KAOS_LEASE_OP_LINE, l2, 5)).status == KAOS_BUSY);
	r.reclaim();
	CHECK(r.k.slots_out(obj::Kind::line) == 1);
	CHECK(r.run(p, close(n)).status == KAOS_OK);
	r.reclaim();
	const Answer a = r.run(p, op(KAOS_LEASE_OP_LINE, l2, 5));
	CHECK(a.status == KAOS_OK);
	const uint64_t w = r.watching(p, a.r1, KAOS_WS_FIRED);
	m.intc().raise_wired(5, false);
	r.until(HostKernel::P::now_ns() + 1'000'000);
	CHECK(r.event(p, w) == KAOS_WS_FIRED);
	CHECK(r.all_back());
}

// D-65: a line that ends between its claim and its delivery, and one made in its place. Nothing is
// delivered to either, and no pin is left.
KAOS_HOST_TEST(hw, line_destroy_race, MachineBuilder::qemu_virt().cores(1))
{
	for (const bool another : {false, true}) {
		HwRig r(m);
		r.k.kernel.arenas[uint8_t(obj::Kind::line)]->reuse_delay = 0;
		Party& p = r.driver();
		const uint64_t l = r.lease(p);
		const uint64_t n = r.run(p, op(KAOS_LEASE_OP_LINE, l, 6)).r1;
		obj::ObjectHeader& o = *r.named(n, &p.d->table);
		uint32_t claims = 0;
		r.k.before_fired = [&](core::intc::LineSlot&) {
			if (claims++ != 0) {
				return;
			}
			r.k.kernel.destroy(o, obj::generation(o.state));
			r.k.reclaim_all();
			// Another in the same slot of the arena, for another source.
			obj::Kernel<World, core::object::Kinds<World>>::Pinned lease;
			CHECK(r.k.kernel.lookup(p.d->table, l, 0, 0, lease) == Status::ok);
			for (uint64_t h = 0, s = 9; another && (o.state & obj::kDead) != 0; s++) {
				REQUIRE(s < HostKernel::kSources);
				CHECK(HostKernel::Hw::line(0, 0, lease, s, p.d->table, h) == KAOS_OK);
			}
		};
		m.intc().raise_wired(6, false);
		r.until(HostKernel::P::now_ns() + 1'000'000);
		CHECK(claims == 1);
		if (another) {
			CHECK_MSG(core::hw::line_of(o).count == 0 && core::hw::line_of(o).source == 9,
			          "a line was told of another's interrupt");
		}
		r.k.before_fired = {};
		CHECK(r.all_back());
	}
}

// §4.3, §4.12: each operation in each state.
KAOS_HOST_TEST(hw, end_table, MachineBuilder::qemu_virt().cores(1))
{
	HwRig r(m);
	Party& p = r.driver();
	const auto is = [&](UserStep step, uint64_t want, const char* what) {
		CHECK_MSG(r.run(p, step).status == want, what);
	};
	const auto abi = [&](uint64_t l) { return r.run(p, op(KAOS_LEASE_OP_STATE, l)).r1; };
	for (const uint32_t how : {0u, 1u, 2u, 3u}) {
		const uint64_t l = r.lease(p), w = r.window(p, l, kMmio, 4);
		const uint64_t n = r.run(p, op(KAOS_LEASE_OP_LINE, l, 11 + how)).r1;
		const uint64_t va = r.map(p, w, 0, 4, 0).r1;
		const uint64_t set =
		    r.watching(p, l, uint64_t{KAOS_WS_QUIESCING} | uint64_t{KAOS_WS_CLEAR});
		CHECK(abi(l) == KAOS_LEASE_HELD && r.event(p, set) == 0);
		is(op(KAOS_LEASE_OP_END, l, 2), KAOS_INVALID, "END with a flag that is none");
		uint64_t due = 0;
		if (how != 3) {
			is(op(KAOS_LEASE_OP_END, l), KAOS_BUSY, "the first END asks");
			due = HostKernel::P::now_ns() + r.k.quiesce_ns;
			CHECK(abi(l) == KAOS_LEASE_QUIESCING);
			CHECK_MSG(r.event(p, set) == KAOS_WS_QUIESCING, "the holder was not asked");
			is(op(KAOS_LEASE_OP_WINDOW, l, kMmio, 1), KAOS_REVOKED, "a window while quiescing");
			is(op(KAOS_LEASE_OP_LINE, l, 20), KAOS_REVOKED, "a line while quiescing");
			is(op(KAOS_LEASE_OP_ACK, n), KAOS_REVOKED, "an ACK while quiescing");
			is(op(KAOS_LEASE_OP_INFO, n), KAOS_OK, "an INFO while quiescing");
			CHECK_MSG(r.mapped(p, va, 4) == 4, "quiescing took the window away");
		}
		switch (how) {
		case 0:
			is(op(KAOS_LEASE_OP_END, l), KAOS_OK, "the second END");
			break;
		case 1:
			is(op(KAOS_LEASE_OP_DONE, l), KAOS_OK, "DONE");
			break;
		case 2:
			r.until(due - 10'000'000);
			CHECK_MSG(r.state(p, l) == LeaseState::Quiescing, "ended before its time");
			r.until(due + 1'000'000);
			CHECK_MSG(r.state(p, l) != LeaseState::Quiescing, "the deadline did nothing");
			break;
		default:
			is(op(KAOS_LEASE_OP_END, l, KAOS_LEASE_END_GONE), KAOS_OK, "END of what is gone");
			break;
		}
		r.reclaim();
		CHECK(abi(l) == KAOS_LEASE_CLEAR && r.mapped(p, va, 4) == 0);
		CHECK_MSG(r.event(p, set) == KAOS_WS_CLEAR, "nobody was told that it is clear");
		is(op(KAOS_LEASE_OP_INFO, n), KAOS_REVOKED, "its line is gone");
		is(op(KAOS_LEASE_OP_END, l), KAOS_OK, "END of a clear lease");
		is(op(KAOS_LEASE_OP_DONE, l), KAOS_OK, "DONE of one");
		is(op(KAOS_LEASE_OP_WINDOW, l, kMmio, 1), KAOS_REVOKED, "a window from one");
		CHECK(r.event(p, set) == 0);
		// A device can be leased again.
		const uint64_t again = r.lease(p);
		is(op(KAOS_LEASE_OP_LINE, again, 11 + how), KAOS_OK, "its source is free");
	}
	CHECK(r.all_back());
}

// More than a step's worth: the lease is Clear when the last is torn down, and not before.
KAOS_HOST_TEST(hw, sever_many, MachineBuilder::qemu_virt().cores(1))
{
	HwRig r(m);
	Party& p = r.driver();
	for (const uint32_t many : {8u, 5 * obj::kStepUnits / 2, 5 * obj::kStepUnits / 2 + 1}) {
		const bool by_close = many % 2 != 0;
		const uint64_t l = r.lease(p);
		std::vector<uint64_t> va;
		std::vector<uint64_t> windows;
		for (uint32_t i = 0; i < many; i++) {
			windows.push_back(r.window(p, l, kMmio + i * kPage, 1));
			va.push_back(r.map(p, windows.back(), 0, 1, 0).r1);
		}
		auto& slot = core::hw::lease_of(*r.named(l, &p.d->table));
		CHECK(slot.derived == many);
		CHECK(r.run(p, close(windows[many / 2])).status == KAOS_OK); // from the list's middle
		CHECK(
		    r.run(p, by_close ? close(l) : op(KAOS_LEASE_OP_END, l, KAOS_LEASE_END_GONE)).status ==
		    KAOS_OK);
		if (slot.derived != 0) {
			CHECK_MSG(HostKernel::Hw::state(slot) != LeaseState::Clear,
			          "clear with something left of it");
		}
		r.reclaim();
		uint64_t left = 0;
		for (const uint64_t at : va) {
			left += r.mapped(p, at, 1);
		}
		CHECK_MSG(left == 0 && r.k.slots_out(obj::Kind::window) == 0,
		          "a severed lease left something of its own");
		if (!by_close) {
			CHECK(r.state(p, l) == LeaseState::Clear);
		}
		for (const uint64_t at : va) {
			(void)r.run(p, user_call(KAOS_SYS_VM_UNMAP, r.self, at, 1));
		}
	}
	CHECK(r.all_back());
}

// The last handle with MANAGE ends a lease, whoever still looks on.
KAOS_HOST_TEST(hw, last_manager, MachineBuilder::qemu_virt().cores(1))
{
	HwRig r(m);
	Party& p = r.driver();
	const uint64_t l = r.lease(p);
	(void)r.window(p, l, kMmio, 1);
	const uint64_t second = r.give(p, *r.named(l, &p.d->table), kAll);
	const uint64_t weak = r.give(p, *r.named(l, &p.d->table), KAOS_RIGHT_INSPECT);
	CHECK(r.run(p, close(l)).status == KAOS_OK && r.state(p, weak) == LeaseState::Held);
	CHECK(r.run(p, close(second)).status == KAOS_OK);
	r.reclaim();
	CHECK(r.state(p, weak) == LeaseState::Clear);
	CHECK(r.all_back());
}

// HLD-01 §4.11: the kernel lets go of the UART while a lease has a window on it.
KAOS_HOST_TEST(hw, console, MachineBuilder::qemu_virt().cores(1))
{
	HwRig r(m);
	Party& p = r.driver();
	const uint64_t l = r.lease(p), page = r.k.console_at;
	const uint64_t beside = r.window(p, l, page + kPage, 1);
	CHECK(beside != 0 && r.k.console_yields == 0);
	const uint64_t w = r.window(p, l, page, 1);
	(void)r.window(p, l, page - kPage, 3);
	CHECK_MSG(r.k.console_yields == 1, "the kernel still has the UART");
	CHECK(r.run(p, close(w)).status == KAOS_OK);
	r.reclaim();
	CHECK_MSG(r.k.console_yields == 1, "the kernel took the UART back from a lease in force");
	CHECK(r.run(p, op(KAOS_LEASE_OP_DONE, l)).status == KAOS_OK);
	r.reclaim();
	CHECK_MSG(r.k.console_yields == 0, "the kernel did not take the UART back");
	CHECK(r.all_back());
}

// A window mapped in two domains, one of which ends first; and a domain that ends with a lease.
KAOS_HOST_TEST(hw, domains_end, MachineBuilder::qemu_virt().cores(1))
{
	HwRig r(m);
	Party& q = r.driver();
	const uint64_t q_self = r.self;
	Party& p = r.driver();
	const uint64_t l = r.lease(p), w = r.window(p, l, kMmio, 600);
	const uint64_t va = r.map(p, w, 0, 600, 0).r1;
	const uint64_t given =
	    r.give(q, *r.named(w, &p.d->table), KAOS_RIGHT_MAP_READ | KAOS_RIGHT_INSPECT);
	const uint64_t there =
	    r.run(q, user_call(KAOS_SYS_VM_MAP, q_self, given, 0, 600, 0, KAOS_PROT_READ)).r1;
	CHECK(core::hw::window_of(*r.named(w, &p.d->table)).maps == 2);
	r.kill(q);
	m.on_core(0, [&] {
		while (!HostKernel::Vm::teardown_step(*q.d)) {
		}
	});
	CHECK(r.mapped(q, there, 600) == 0 && r.astray(p, va, kMmio, 600) == 0);
	CHECK(core::hw::window_of(*r.named(w, &p.d->table)).maps == 1);
	CHECK(r.all_back()); // with the lease held
}

// §4.7: the addresses are the device's: a page is found in the window of the reach that has it, and
// one in neither leaves nothing on loan.
KAOS_HOST_TEST(hw, attach_addresses, MachineBuilder::qemu_virt().cores(1))
{
	HwRig r(m);
	Party& p = r.driver();
	const uint64_t l = r.lease(p), mem = r.pages_of(p, 3, KAOS_MEM_EAGER);
	std::array<uint64_t, 3> pa{};
	for (uint32_t i = 0; i < 3; i++) {
		pa[i] = mem::pa_of(r.frame(p, mem, i));
	}
	r.k.reach = {.nwin = 2,
	             .reserved = 0,
	             .win = {{pa[0], pa[0] + kPage - 1, 0}, {pa[1], pa[1] + kPage - 1, 0x8000'0000}}};
	const uint64_t s = r.run(p, op(KAOS_LEASE_OP_STREAM, l, 7)).r1;
	const Answer a = r.attach(p, s, mem, 0, 2);
	CHECK(a.status == KAOS_OK && a.r2 == 2);
	CHECK(r.address(0) == pa[0]);
	CHECK_MSG(r.address(1) == pa[1] - 0x8000'0000, "a device was given the CPU's address");
	CHECK(r.attach(p, s, mem, 0, 3).status == KAOS_OUT_OF_RANGE);
	CHECK(r.loans(r.frame(p, mem, 0)) == 1 && r.loans(r.frame(p, mem, 1)) == 1 &&
	      r.loans(r.frame(p, mem, 2)) == 0);
	CHECK(r.stream(p, s).attaches == 1 && r.stream(p, s).pages_loaned == 2);
	CHECK(r.all_back());
}

// §6's rows for streams, and the steps of an attachment larger than one.
KAOS_HOST_TEST(hw, attach_table, MachineBuilder::qemu_virt().cores(1))
{
	HwRig r(m);
	Party& p = r.driver();
	const uint64_t l = r.lease(p);
	const auto is = [&](const Answer& a, uint64_t want, const char* what) {
		CHECK_MSG(a.status == want, what);
		return a.r1;
	};
	const uint64_t s = is(r.run(p, op(KAOS_LEASE_OP_STREAM, l, 1)), KAOS_OK, "a stream");
	is(r.run(p, op(KAOS_LEASE_OP_STREAM, l, 1)), KAOS_BUSY, "one more of the device");
	is(r.run(p, op(KAOS_LEASE_OP_STREAM, l, 2)), KAOS_OK, "another device's");
	const uint64_t mem = r.pages_of(p, 300); // of holes
	is(r.attach(p, s, mem, 0, 0), KAOS_INVALID, "no pages");
	is(r.attach(p, s, mem, 0, 513), KAOS_INVALID, "too many pages");
	is(r.attach(p, s, mem, 0, 1, 0), KAOS_INVALID, "no direction");
	is(r.attach(p, s, mem, 0, 1, 4), KAOS_INVALID, "a direction that is none");
	is(r.attach(p, s, mem, 299, 2), KAOS_INVALID, "past the memory's end");
	is(r.attach(p, s, mem, ~uint64_t{0}, 2), KAOS_INVALID, "far past it");
	is(r.attach(p, s, l, 0, 1), KAOS_BAD_HANDLE, "a lease is no memory");
	is(r.attach(p, s, mem, 0, 1, 3, 8), KAOS_BAD_ADDRESS, "addresses to nowhere");
	const uint64_t ro = r.give(p, *r.named(mem, &p.d->table), KAOS_RIGHT_MAP_READ);
	is(r.attach(p, s, ro, 0, 1), KAOS_NO_RIGHTS, "memory without the right to write");
	is(r.run(p, op(KAOS_LEASE_OP_ATTACH, s, 8, r.kOut)), KAOS_BAD_ADDRESS, "a request nowhere");
	// The addresses run off their page at the third step: the first two steps' loans end.
	const uint64_t edge = kReq + kPage - 40 * sizeof(uint64_t);
	is(r.attach(p, s, mem, 0, 100, 3, edge), KAOS_BAD_ADDRESS, "half the addresses to nowhere");
	uint32_t left = 0;
	for (uint32_t i = 0; i < 100; i++) {
		const mem::Pfn f = r.frame(p, mem, i);
		left += f != mem::kNoPfn ? r.loans(f) : 0;
	}
	CHECK_MSG(left == 0 && r.stream(p, s).attaches == 0, "a refused attachment left loans");

	const uint64_t id = is(r.attach(p, s, mem, 10, 290), KAOS_OK, "many steps' pages");
	for (uint32_t i = 0; i < 290; i++) {
		REQUIRE(r.address(i) == mem::pa_of(r.frame(p, mem, 10 + i)));
		CHECK(r.loans(r.frame(p, mem, 10 + i)) == 1);
	}
	is(r.run(p, op(KAOS_LEASE_OP_DETACH, s, id + 1)), KAOS_INVALID, "an id that is none");
	is(r.run(p, op(KAOS_LEASE_OP_DETACH, s, id)), KAOS_OK, "a detach");
	is(r.run(p, op(KAOS_LEASE_OP_DETACH, s, id)), KAOS_INVALID, "a second one");
	CHECK(r.loans(r.frame(p, mem, 10)) == 0 && r.stream(p, s).pages_loaned == 0);
	const uint64_t next = is(r.attach(p, s, mem, 0, 1), KAOS_OK, "the record again");
	CHECK(next != id && (next & 0xFF) == (id & 0xFF));
	is(r.run(p, op(KAOS_LEASE_OP_DETACH, s, id)), KAOS_INVALID, "the old id");
	// Every record, then one more.
	uint64_t third = 0;
	for (uint32_t i = 1; i < core::hw::kAttachMax; i++) {
		const uint64_t h = is(r.attach(p, s, mem, i, 1), KAOS_OK, "up to the limit");
		third = i == 3 ? h : third;
	}
	is(r.attach(p, s, mem, 0, 1), KAOS_LIMIT, "one past the limit");
	is(r.run(p, op(KAOS_LEASE_OP_DETACH, s, third)), KAOS_OK, "one of them back");
	is(r.attach(p, s, mem, 0, 1), KAOS_OK, "and one in its place");
	// The pool: 32 times 512 pages.
	const uint64_t s2 = is(r.run(p, op(KAOS_LEASE_OP_STREAM, l, 3)), KAOS_OK, "a third stream");
	const uint64_t big = r.pages_of(p, 512);
	for (uint32_t i = 0; i < 32; i++) {
		is(r.attach(p, s2, big, 0, 500), KAOS_OK, "up to the pool's end");
	}
	is(r.attach(p, s2, big, 0, 500), KAOS_LIMIT, "past the pool's end");
	is(r.attach(p, s2, big, 0, 384), KAOS_OK, "what is left of it");
	is(r.attach(p, s2, big, 0, 1), KAOS_LIMIT, "nothing is");
	CHECK(r.loans(r.frame(p, big, 0)) == 33 && r.stream(p, s2).pages_loaned == 16384);
	// A stream that ends with all that: its loans end with it, and so do the first one's.
	is(r.run(p, op(KAOS_LEASE_OP_DESTROY_DERIVED, l, s2)), KAOS_OK, "the stream's end");
	r.reclaim();
	CHECK(r.loans(r.frame(p, big, 0)) == 0 && r.loans(r.frame(p, mem, 0)) == 2);
	is(r.run(p, op(KAOS_LEASE_OP_STREAM, l, 3)), KAOS_OK, "its device again");
	is(r.run(p, op(KAOS_LEASE_OP_DONE, l)), KAOS_OK, "the lease's end");
	r.reclaim();
	CHECK(r.state(p, l) == LeaseState::Clear && r.loans(r.frame(p, mem, 0)) == 0);
	is(r.attach(p, s, mem, 0, 1), KAOS_REVOKED, "an attach after it");
	CHECK(r.all_back());
}

// A lease that is asked to end: nothing new, and its holder takes its pages back.
KAOS_HOST_TEST(hw, detach_quiescing, MachineBuilder::qemu_virt().cores(1))
{
	HwRig r(m);
	Party& p = r.driver();
	const uint64_t l = r.lease(p), mem = r.pages_of(p, 40);
	const uint64_t s = r.run(p, op(KAOS_LEASE_OP_STREAM, l, 1)).r1;
	const uint64_t id = r.attach(p, s, mem, 0, 40).r1;
	CHECK(r.run(p, op(KAOS_LEASE_OP_END, l)).status == KAOS_BUSY);
	CHECK(r.attach(p, s, mem, 0, 1).status == KAOS_REVOKED);
	CHECK(r.run(p, op(KAOS_LEASE_OP_STREAM_SYNC, s, id, 0, 1)).status != KAOS_OK);
	CHECK(r.run(p, op(KAOS_LEASE_OP_DETACH, s, id)).status == KAOS_OK);
	CHECK(r.loans(r.frame(p, mem, 0)) == 0);
	CHECK(r.all_back());
}

// D-71 (LLD-02.4 §8 "Shrink"): pages on loan, and their memory cut to nothing. The device has the
// frames until the loan ends.
KAOS_HOST_TEST(hw, loans_shrink, MachineBuilder::qemu_virt().cores(1))
{
	HwRig r(m);
	Party& p = r.driver();
	const uint64_t s = r.run(p, op(KAOS_LEASE_OP_STREAM, r.lease(p), 1)).r1;
	const uint64_t mem = r.pages_of(p, 40, KAOS_MEM_RESIZABLE, 40);
	std::array<mem::Pfn, 40> f{};
	const uint64_t id = r.attach(p, s, mem, 0, 40).r1;
	for (uint32_t i = 0; i < 40; i++) {
		f[i] = r.frame(p, mem, i);
	}
	const uint64_t out = r.k.frames_out;
	CHECK(r.run(p, user_call(KAOS_SYS_MEM, KAOS_MEM_OP_RESIZE, mem, 0)).status == KAOS_OK);
	uint32_t draining = 0;
	for (const mem::Pfn x : f) {
		draining += mem::meta<HostKernel::FrameWorld>(x).state == mem::FrameState::Draining &&
		            mem::sharers<HostKernel::FrameWorld>(x) == 1;
	}
	CHECK_MSG(draining == 40, "a frame on loan went with its memory's page");
	CHECK(r.k.frames_out + 1 >= out); // the index's own at most
	const uint64_t before = r.k.frames_out;
	CHECK(r.run(p, op(KAOS_LEASE_OP_DETACH, s, id)).status == KAOS_OK);
	CHECK(before - r.k.frames_out == 40);
	// The same with the memory's end instead.
	const uint64_t gone = r.pages_of(p, 20);
	const uint64_t id2 = r.attach(p, s, gone, 0, 20).r1;
	CHECK(r.run(p, destroy(gone)).status == KAOS_OK);
	r.reclaim();
	const uint64_t kept = r.k.frames_out;
	CHECK(r.run(p, op(KAOS_LEASE_OP_DETACH, s, id2)).status == KAOS_OK);
	CHECK(kept - r.k.frames_out == 20);
	CHECK(r.all_back());
}

// A device whose accesses the caches do not see (LLD-01.8 §4.8's model of one).
KAOS_HOST_TEST(hw, attach_noncoherent, MachineBuilder::qemu_virt().cores(1))
{
	HwRig r(m);
	r.k.noncoherent = 5;
	Party& p = r.driver();
	const uint64_t s = r.run(p, op(KAOS_LEASE_OP_STREAM, r.lease(p), 5)).r1;
	const uint64_t mem = r.pages_of(p, 2, KAOS_MEM_EAGER);
	crucible::cache::set_facts({});
	CHECK(r.attach(p, s, mem, 0, 2).status == KAOS_UNSUPPORTED);
	crucible::cache::set_facts({.cbom_block = 64});
	host::DmaModel& d = m.dma();
	const uint64_t a = mem::pa_of(r.frame(p, mem, 0)), b = mem::pa_of(r.frame(p, mem, 1));
	for (const uint64_t pa : {a, b}) {
		d.declare_noncoherent(pa, kPage);
		d.cpu_write(pa, kPage); // the zeroes, or the program's data
	}
	const uint64_t id = r.attach(p, s, mem, 0, 2).r1;
	crucible::dma_fence(); // the driver's, before it tells the device
	d.device_read(a, kPage);
	CHECK_MSG(d.violations().empty(), "a device read what the attach had not written back");
	d.device_write(b, kPage);
	// A look at what the device wrote, then more of it: SYNC between.
	const auto maintain = [&](uint64_t offset, uint64_t length, uint64_t way) {
		return r
		    .run(p,
		         user_call(KAOS_SYS_LEASE, KAOS_LEASE_OP_STREAM_SYNC, s, id, offset, length, way))
		    .status;
	};
	CHECK(maintain(kPage, kPage, KAOS_SYNC_AFTER_DEVICE_WRITE) == KAOS_OK);
	d.cpu_read(b, kPage);
	CHECK(maintain(kPage, kPage, KAOS_SYNC_BEFORE_DEVICE_WRITE) == KAOS_OK);
	d.device_write(b, kPage);
	d.cpu_write(a + 100, 8);
	CHECK(maintain(100, 8, KAOS_SYNC_TO_DEVICE) == KAOS_OK);
	crucible::dma_fence();
	d.device_read(a, kPage);
	CHECK(r.run(p, op(KAOS_LEASE_OP_DETACH, s, id)).status == KAOS_OK);
	d.cpu_read(b, kPage);
	CHECK(d.violations().empty());
	for (const std::string& v : d.violations()) {
		std::fprintf(stderr, "dma: %s\n", v.c_str());
	}
	// STREAM_SYNC's rows.
	const uint64_t big = r.pages_of(p, 100);
	const uint64_t id2 = r.attach(p, s, big, 0, 100).r1;
	const auto row = [&](uint64_t offset, uint64_t length, uint64_t way, uint64_t want) {
		CHECK(r.run(p, user_call(KAOS_SYS_LEASE, KAOS_LEASE_OP_STREAM_SYNC, s, id2, offset, length,
		                         way))
		          .status == want);
	};
	row(0, 100 * kPage, 1, KAOS_OK); // by steps
	row(3, 100 * kPage - 3, 2, KAOS_OK);
	row(0, 0, 1, KAOS_INVALID);
	row(0, 1, 0, KAOS_INVALID);
	row(0, 1, 4, KAOS_INVALID);
	row(0, (2 << 20) + 1, 1, KAOS_LIMIT);
	row(1, 100 * kPage, 1, KAOS_OUT_OF_RANGE);
	row(~uint64_t{0}, 2, 1, KAOS_OUT_OF_RANGE);
	CHECK(r.run(p, user_call(KAOS_SYS_LEASE, KAOS_LEASE_OP_STREAM_SYNC, s, id, 0, 1, 1)).status ==
	      KAOS_INVALID);
	crucible::cache::set_facts({});
	CHECK(r.all_back());
}

// §4.11: what a trap may call, on a board whose firmware can reset it and on one where it hangs.
KAOS_HOST_TEST(hw, trap, MachineBuilder::qemu_virt().cores(1))
{
	HwRig r(m);
	Party& p = r.driver();
	const uint64_t l = r.lease(p);
	const auto is = [&](UserStep step, uint64_t want, const char* what) {
		const Answer a = r.run(p, step);
		CHECK_MSG(a.status == want, what);
		return a.r1;
	};
	const auto fn = [](uint64_t trap, uint64_t f, uint64_t a = 0, uint64_t b = 0) {
		return op(KAOS_LEASE_OP_TRAP_CALL, trap, f, a, b);
	};
	is(op(KAOS_LEASE_OP_TRAP, l, 0x80), KAOS_INVALID, "a function that is none");
	is(op(KAOS_LEASE_OP_TRAP, l, 0x40), KAOS_UNSUPPORTED, "FW_REG");
	const uint64_t all = is(op(KAOS_LEASE_OP_TRAP, l, 0x3F), KAOS_OK, "every function");
	const uint64_t clock =
	    is(op(KAOS_LEASE_OP_TRAP, l, 1 << KAOS_TRAP_FN_CLOCK_SET), KAOS_OK, "the clock only");
	is(fn(clock, KAOS_TRAP_FN_SYSTEM_OFF), KAOS_NO_RIGHTS, "a trap called what it may not");
	is(fn(clock, KAOS_TRAP_FN_PROBE), KAOS_NO_RIGHTS, "nor may it ask");
	is(fn(all, 7), KAOS_INVALID, "function 7");
	CHECK(r.k.resets.empty());
	for (const bool broken : {false, true}) {
		r.k.srst_broken = broken;
		for (uint64_t f = 0; f <= 6; f++) {
			const bool there = f == 0 || f == 5 || (f <= 2 && !broken);
			CHECK(is(fn(all, KAOS_TRAP_FN_PROBE, f), KAOS_OK, "a probe") == (there ? 1 : 0));
		}
	}
	is(fn(all, KAOS_TRAP_FN_PROBE, 7), KAOS_INVALID, "a probe of function 7");
	is(fn(all, KAOS_TRAP_FN_SYSTEM_RESET), KAOS_UNSUPPORTED, "a reset that would hang");
	CHECK(r.k.resets.empty());
	r.k.srst_broken = false;
	is(fn(all, KAOS_TRAP_FN_SYSTEM_RESET, KAOS_RESET_COLD), KAOS_UNSUPPORTED, "refused");
	is(fn(all, KAOS_TRAP_FN_SYSTEM_RESET, KAOS_RESET_WARM), KAOS_UNSUPPORTED, "refused");
	is(fn(all, KAOS_TRAP_FN_SYSTEM_RESET, 2), KAOS_INVALID, "a reset that is none");
	is(fn(all, KAOS_TRAP_FN_SYSTEM_OFF), KAOS_UNSUPPORTED, "refused");
	CHECK(r.k.resets == std::vector<uint32_t>({1, 2, 0}));
	is(fn(all, KAOS_TRAP_FN_WARM_BOOT), KAOS_UNSUPPORTED, "not built");
	is(fn(all, KAOS_TRAP_FN_TRACE), KAOS_UNSUPPORTED, "not built");
	is(fn(clock, KAOS_TRAP_FN_CLOCK_SET, 5, 1'000'000'000), KAOS_INVALID, "too many ns");
	CHECK(kaos_support_utc(&r.k.support_page).seconds == 0);
	const uint64_t before = m.time_now();
	is(fn(clock, KAOS_TRAP_FN_CLOCK_SET, 1'800'000'000, 999'999'999), KAOS_OK, "the clock");
	const kaos_utc u = kaos_support_utc(&r.k.support_page);
	CHECK(u.seconds == 1'800'000'000 && u.nanoseconds == 999'999'999 && u.ticks_at >= before &&
	      u.ticks_at <= m.time_now() && r.k.support_page.utc_seq == 2);
	is(op(KAOS_LEASE_OP_DESTROY_DERIVED, l, all), KAOS_OK, "its end");
	is(fn(all, KAOS_TRAP_FN_PROBE), KAOS_REVOKED, "and nothing after it");
	is(op(KAOS_LEASE_OP_END, l), KAOS_BUSY, "END");
	is(fn(clock, KAOS_TRAP_FN_CLOCK_SET, 1, 1), KAOS_REVOKED, "nor while quiescing");
	CHECK(r.all_back());
}
