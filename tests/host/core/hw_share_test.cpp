// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The hardware objects that share a machine out (LLD-02.6 §4.2, §4.5.4, §4.8 to §4.10): divided
// leases, parts, the unconfined and the quarantined, supplies, and a line that is polled or
// moderated. Every case ends with every slot and frame back.
#include "hw_rig.hpp"

namespace {

using core::hw::Idx;
using obj::Kind;
constexpr uint64_t kSpec = kReq + 0x400, kHandles = kReq + 0x800, kList = kReq + 0x900;
constexpr uint32_t kListed = 32;

struct ShareRig : HwRig {
	using HwRig::HwRig;

	template <class T> T& there(uint64_t va)
	{
		return *reinterpret_cast<T*>(reinterpret_cast<std::byte*>(at_req) + (va - kReq));
	}
	static kaos_lease_spec nothing()
	{
		kaos_lease_spec s{};
		s.bus_lo = 1; // no bus
		return s;
	}
	// `pages` of the registers at kMmio, from `page` on.
	static kaos_lease_spec registers(uint64_t page, uint64_t pages)
	{
		kaos_lease_spec s = nothing();
		s.mmio[0] = {kMmio + page * kPage, pages};
		return s;
	}
	static kaos_dma_id device(uint32_t first, uint32_t count = 1, uint64_t hi = ~uint64_t{0})
	{
		kaos_dma_id d{};
		d.first = first;
		d.count = count;
		d.flags = KAOS_DMA_COHERENT;
		d.nwin = 1;
		d.win[0] = {0, hi, 0};
		return d;
	}
	Answer divide(Party& p, uint64_t l, const kaos_lease_spec& s, uint64_t pass = 3)
	{
		there<kaos_lease_spec>(kSpec) = s;
		return run(p, op(KAOS_LEASE_OP_DIVIDE, l, kSpec, pass));
	}
	Answer offer(Party& p, uint64_t l, const kaos_lease_spec& s, std::span<const uint64_t> supplies,
	             uint64_t pass = 3)
	{
		there<kaos_lease_spec>(kSpec) = s;
		std::ranges::copy(supplies, &there<uint64_t>(kHandles));
		return run(p, user_call(KAOS_SYS_LEASE, KAOS_LEASE_OP_PART_OFFER, l, kSpec, kHandles,
		                        supplies.size(), pass));
	}
	Answer claim(Party& p, uint64_t part) { return run(p, op(KAOS_LEASE_OP_PART_CLAIM, part)); }
	Answer supply(Party& p, std::span<const uint64_t> parents = {})
	{
		std::ranges::copy(parents, &there<uint64_t>(kHandles));
		return run(p,
		           user_call(KAOS_SYS_SUPPLY, KAOS_SUPPLY_OP_CREATE, kHandles, parents.size(), 0));
	}
	Answer supply_op(Party& p, uint64_t what, uint64_t s, uint64_t a2 = 0)
	{
		return run(p, user_call(KAOS_SYS_SUPPLY, what, s, a2));
	}
	hwlife::SupplyState supply_state(Party& p, uint64_t s)
	{
		return core::hw::supply_of(*named(s, &p.d->table)).body.state;
	}
	Answer unconfined(Party& p, uint64_t l, uint64_t room = kListed)
	{
		return run(p, op(KAOS_LEASE_OP_UNCONFINED, l, kList, room));
	}
	kaos_unconfined& listed(uint32_t i) { return (&there<kaos_unconfined>(kList))[i]; }
	uint32_t status(Party& p, UserStep s) { return uint32_t(run(p, s).status); }
	bool clear(Party& p, uint64_t l) { return state(p, l) == LeaseState::Clear; }
};

} // namespace

// ---- §4.2 --------------------------------------------------------------------------------------

KAOS_HOST_TEST(hw_share, divide, MachineBuilder::qemu_virt().cores(1))
{
	ShareRig r(m);
	Party& p = r.driver();
	const auto is = [&](const Answer& a, uint64_t want, const char* what) {
		CHECK_MSG(a.status == want && (want == KAOS_OK || a.r1 == 0), what);
		return a.r1;
	};
	const uint64_t root = r.lease(p);
	kaos_lease_spec s = ShareRig::registers(0, 16);
	s.wires[0] = {5, 3};
	s.dma[0] = ShareRig::device(10, 4);
	s.dma[0].flags = 0;
	s.trap_mask = 1 << KAOS_TRAP_FN_PROBE;
	s.msi = 2;
	const uint64_t bus = is(r.divide(p, root, s), KAOS_OK, "a child of the root");
	const auto window = [&](uint64_t l, uint64_t page, uint64_t pages) {
		return r.run(p, op(KAOS_LEASE_OP_WINDOW, l, kMmio + page * kPage, pages));
	};
	// What it covers and what it does not.
	is(window(bus, 16, 1), KAOS_OUT_OF_RANGE, "a window past the spec");
	is(window(bus, 15, 2), KAOS_OUT_OF_RANGE, "a window half past it");
	is(r.run(p, op(KAOS_LEASE_OP_LINE, bus, 8)), KAOS_OUT_OF_RANGE, "a wire past it");
	is(r.run(p, op(KAOS_LEASE_OP_STREAM, bus, 14)), KAOS_OUT_OF_RANGE, "a device past it");
	is(r.run(p, op(KAOS_LEASE_OP_TRAP, bus, 3)), KAOS_NO_RIGHTS, "a trap past its mask");
	is(r.run(p, op(KAOS_LEASE_OP_PLATFORM, bus, kEvents)), KAOS_NO_RIGHTS, "the platform");
	is(r.run(p, op(KAOS_LEASE_OP_MSI, bus, 0)), KAOS_UNSUPPORTED, "messages on a PLIC");
	is(r.run(p, op(KAOS_LEASE_OP_MSI, root, 64)), KAOS_INVALID, "a core that cannot be");
	// What it covers is not the root's any more.
	is(window(root, 3, 1), KAOS_CONFLICT, "a child's page of its parent");
	is(r.run(p, op(KAOS_LEASE_OP_LINE, root, 6)), KAOS_CONFLICT, "a child's wire of its parent");
	is(r.run(p, op(KAOS_LEASE_OP_STREAM, root, 12)), KAOS_CONFLICT, "its device");
	is(r.divide(p, root, ShareRig::registers(15, 2)), KAOS_CONFLICT, "an overlapping sibling");
	kaos_lease_spec same = ShareRig::nothing();
	same.wires[3] = {7, 1};
	is(r.divide(p, root, same), KAOS_CONFLICT, "one with a wire of its");
	same = ShareRig::nothing();
	same.dma[2] = ShareRig::device(13, 9);
	is(r.divide(p, root, same), KAOS_CONFLICT, "one with a device of its");
	// Nor can it give away what it uses itself.
	const uint64_t own = is(window(bus, 2, 2), KAOS_OK, "a window of the child's");
	is(r.divide(p, bus, ShareRig::registers(3, 1)), KAOS_CONFLICT, "a page with a window");
	const uint64_t line = is(r.run(p, op(KAOS_LEASE_OP_LINE, bus, 5)), KAOS_OK, "a line");
	same = ShareRig::nothing();
	same.wires[0] = {5, 1};
	is(r.divide(p, bus, same), KAOS_CONFLICT, "a wire with a line");
	is(r.run(p, op(KAOS_LEASE_OP_DESTROY_DERIVED, root, line)), KAOS_OK, "a descendant's line");
	is(r.divide(p, bus, same), KAOS_OK, "which was in the way");
	is(r.run(p, op(KAOS_LEASE_OP_DESTROY_DERIVED, root, own)), KAOS_OK, "and its window");
	// Nothing widens.
	is(r.divide(p, bus, ShareRig::registers(8, 9)), KAOS_OUT_OF_RANGE, "registers past its own");
	kaos_lease_spec wide = ShareRig::nothing();
	wide.dma[0] = ShareRig::device(10);
	is(r.divide(p, bus, wide), KAOS_OUT_OF_RANGE, "a device that the caches are said to see");
	wide = ShareRig::nothing();
	wide.trap_mask = 3;
	is(r.divide(p, bus, wide), KAOS_OUT_OF_RANGE, "more functions");
	wide = ShareRig::nothing();
	wide.msi = 3;
	is(r.divide(p, bus, wide), KAOS_OUT_OF_RANGE, "more messages");
	wide.msi = 2;
	is(r.divide(p, bus, wide), KAOS_OK, "all its messages");
	is(r.run(p, op(KAOS_LEASE_OP_MSI, bus, 0)), KAOS_LIMIT, "one more, its own");
	// Specs that say nothing sensible.
	const auto bad = [&](auto&& change, const char* what) {
		kaos_lease_spec b = ShareRig::nothing();
		b.dma[0] = ShareRig::device(100);
		change(b);
		is(r.divide(p, root, b), KAOS_INVALID, what);
	};
	bad([](auto& b) { b.mmio[1] = {kMmio + 8, 1}; }, "a crooked base");
	bad([](auto& b) { b.mmio[1] = {kMmio, uint64_t{1} << 52}; }, "too many pages");
	bad([](auto& b) { b.wires[0] = {0, 1}; }, "wire 0");
	bad([](auto& b) { b.dma[0].unit = 1; }, "an IOMMU");
	bad([](auto& b) { b.dma[0].nwin = 3; }, "three windows");
	bad([](auto& b) { b.dma[0].win[0].phys_hi = 5; }, "half a page's reach");
	bad([](auto& b) { b.trap_mask = 1 << 7; }, "a function that is none");
	bad([](auto& b) { b.flags = 2; }, "a flag that is none");
	is(r.divide(p, root, ShareRig::nothing(), 4), KAOS_INVALID, "rights that are none");
	is(r.run(p, op(KAOS_LEASE_OP_DIVIDE, root, 8)), KAOS_BAD_ADDRESS, "a spec nowhere");
	const uint64_t ram = m.config().ram.front().base;
	kaos_lease_spec no = ShareRig::nothing();
	no.mmio[0] = {ram, 1};
	is(r.divide(p, root, no), KAOS_OUT_OF_RANGE, "RAM, which a root does not cover");
	// What a child gives back, its parent has again.
	is(r.run(p, op(KAOS_LEASE_OP_DONE, bus)), KAOS_OK, "the child's end");
	r.reclaim();
	CHECK(r.clear(p, bus));
	is(window(root, 3, 1), KAOS_OK, "its page again");
	is(r.divide(p, bus, ShareRig::nothing()), KAOS_REVOKED, "a child of what is over");
	CHECK(r.all_back());
}

KAOS_HOST_TEST(hw_share, divide_rights, MachineBuilder::qemu_virt().cores(1))
{
	ShareRig r(m);
	Party& p = r.driver();
	const uint64_t root = r.lease(p);
	kaos_lease_spec s = ShareRig::nothing();
	s.dma[0] = ShareRig::device(1);
	const uint64_t weak = r.divide(p, root, s, 0).r1;
	CHECK_MSG(r.status(p, op(KAOS_LEASE_OP_STREAM, weak, 1)) == KAOS_NO_RIGHTS, "K.49");
	CHECK(r.divide(p, weak, ShareRig::nothing()).status == KAOS_NO_RIGHTS);
	s.dma[0] = ShareRig::device(2);
	const uint64_t direct = r.divide(p, root, s, KAOS_LEASE_DIVIDE_PASS_DMA_DIRECT).r1;
	CHECK(r.status(p, op(KAOS_LEASE_OP_STREAM, direct, 2)) == KAOS_OK);
	CHECK(r.divide(p, direct, ShareRig::nothing()).status == KAOS_NO_RIGHTS);
	// Passing on is no way to more than one has.
	s.dma[0] = ShareRig::device(3);
	const uint64_t only = r.divide(p, root, s, KAOS_LEASE_DIVIDE_PASS_DIVIDE).r1;
	const uint64_t below = r.divide(p, only, s, 3).r1;
	CHECK(below != 0);
	CHECK_MSG(r.status(p, op(KAOS_LEASE_OP_STREAM, below, 3)) == KAOS_NO_RIGHTS,
	          "a child has a right that its parent has not");
	CHECK(r.all_back());
}

KAOS_HOST_TEST(hw_share, divide_reach, MachineBuilder::qemu_virt().cores(1))
{
	ShareRig r(m);
	Party& p = r.driver();
	const uint64_t root = r.lease(p), mem = r.pages_of(p, 2, KAOS_MEM_EAGER);
	const uint64_t a = mem::pa_of(r.frame(p, mem, 0)), b = mem::pa_of(r.frame(p, mem, 1));
	kaos_lease_spec s = ShareRig::nothing();
	s.dma[0] = ShareRig::device(4);
	s.dma[0].win[0] = {a, a + kPage - 1, a - kPage}; // the device sees it at its second page
	const uint64_t bus = r.divide(p, root, s).r1;
	REQUIRE(bus != 0);
	kaos_lease_spec wide = s;
	wide.dma[0].win[0] = {0, ~uint64_t{0}, 0};
	const Answer w = r.divide(p, bus, wide);
	if (w.status == KAOS_OK) {
		const uint64_t out = r.run(p, op(KAOS_LEASE_OP_STREAM, w.r1, 4)).r1;
		CHECK_MSG(r.attach(p, out, mem, 1, 1).status != KAOS_OK,
		          "a device reaches a frame that its bus does not");
	}
	CHECK(w.status == KAOS_OUT_OF_RANGE);
	REQUIRE(w.status != KAOS_OK);
	wide.dma[0].win[0] = {a, a + kPage - 1, 0};
	CHECK_MSG(r.divide(p, bus, wide).status == KAOS_OUT_OF_RANGE, "at another address");
	const uint64_t drv = r.divide(p, bus, s).r1;
	const uint64_t st = r.run(p, op(KAOS_LEASE_OP_STREAM, drv, 4)).r1;
	CHECK(r.attach(p, st, mem, 0, 1).status == KAOS_OK && r.address(0) == kPage);
	CHECK(r.attach(p, st, mem, 1, 1).status == KAOS_OUT_OF_RANGE);
	CHECK(r.loans(mem::Pfn(b / kPage)) == 0);
	CHECK(r.all_back());
}

// The end of a tree: from the leaves up, whoever begins it.
KAOS_HOST_TEST(hw_share, tree_ends, MachineBuilder::qemu_virt().cores(1))
{
	ShareRig r(m);
	Party& p = r.driver();
	const auto tree = [&](uint64_t& top, uint64_t& mid, std::array<uint64_t, 3>& leaf) {
		top = r.divide(p, r.lease(p), ShareRig::registers(0, 32)).r1;
		mid = r.divide(p, top, ShareRig::registers(8, 24)).r1;
		for (uint32_t i = 0; i < 3; i++) {
			leaf[i] = r.divide(p, mid, ShareRig::registers(8 + i, 1)).r1;
			const uint64_t w = r.window(p, leaf[i], kMmio + (8 + i) * kPage, 1);
			CHECK(r.map(p, w, 0, 1, kVa + i * kPage).status == KAOS_OK);
		}
	};
	uint64_t top = 0, mid = 0;
	std::array<uint64_t, 3> leaf{};
	tree(top, mid, leaf);
	const uint64_t set = r.watching(p, leaf[1], KAOS_WS_QUIESCING | KAOS_WS_CLEAR);
	// Asked: so is everything below, and nothing is taken yet.
	CHECK(r.status(p, op(KAOS_LEASE_OP_END, top)) == KAOS_BUSY);
	r.reclaim();
	CHECK(r.event(p, set) == KAOS_WS_QUIESCING);
	for (const uint64_t l : {mid, leaf[0], leaf[1], leaf[2]}) {
		CHECK_MSG(r.state(p, l) == LeaseState::Quiescing, "a child was not asked");
	}
	CHECK(r.mapped(p, kVa, 3) == 3);
	CHECK(r.status(p, op(KAOS_LEASE_OP_DONE, leaf[1])) == KAOS_OK);
	r.reclaim();
	CHECK(r.event(p, set) == KAOS_WS_CLEAR && r.mapped(p, kVa, 3) == 2);
	// The end of the one between: those below it first, and what is above it goes on.
	CHECK(r.status(p, op(KAOS_LEASE_OP_DONE, mid)) == KAOS_OK);
	const bool early = r.clear(p, mid);
	CHECK_MSG(!early, "a lease is Clear before its children");
	REQUIRE(!early); // the control's kernel ends nothing more
	r.reclaim();
	CHECK(r.clear(p, mid) && r.clear(p, leaf[0]) && r.clear(p, leaf[2]));
	CHECK(r.mapped(p, kVa, 3) == 0 && r.state(p, top) == LeaseState::Quiescing);
	// Its deadline does the rest.
	r.until(HostKernel::P::now_ns() + 2 * r.k.quiesce_ns);
	r.reclaim();
	CHECK(r.clear(p, top));
	// Nobody lets go: the deadline is everybody's.
	tree(top, mid, leaf);
	CHECK(r.status(p, op(KAOS_LEASE_OP_END, top)) == KAOS_BUSY);
	r.reclaim();
	r.until(HostKernel::P::now_ns() + 2 * r.k.quiesce_ns);
	r.reclaim();
	CHECK(r.clear(p, top) && r.clear(p, mid) && r.clear(p, leaf[2]) && r.mapped(p, kVa, 3) == 0);
	// The last handle that may manage it, and the lease itself.
	tree(top, mid, leaf);
	CHECK(r.status(p, user_call(KAOS_SYS_CAP_CLOSE, top, 0)) == KAOS_OK);
	r.reclaim();
	CHECK(r.clear(p, leaf[0]) && r.mapped(p, kVa, 3) == 0);
	tree(top, mid, leaf);
	CHECK(r.status(p, destroy(mid)) == KAOS_OK);
	r.reclaim();
	CHECK(r.clear(p, leaf[0]) && r.state(p, top) == LeaseState::Held);
	CHECK(r.divide(p, top, ShareRig::registers(8, 24)).status == KAOS_OK);
	CHECK(r.all_back());
}

KAOS_HOST_TEST(hw_share, tree_limits, MachineBuilder::qemu_virt().cores(1))
{
	ShareRig r(m);
	Party& p = r.driver();
	const uint64_t root = r.lease(p);
	uint64_t l = root;
	for (uint32_t i = 0; i < core::hw::kLeaseDepth; i++) {
		l = r.divide(p, l, ShareRig::registers(0, 1)).r1;
		REQUIRE(l != 0);
	}
	CHECK(r.divide(p, l, ShareRig::registers(0, 1)).status == KAOS_LIMIT);
	const uint64_t wide = r.divide(p, root, ShareRig::registers(1, 64)).r1;
	for (uint32_t i = 0; i < core::hw::kLeaseChildren; i++) {
		REQUIRE(r.divide(p, wide, ShareRig::registers(1 + i, 1)).status == KAOS_OK);
	}
	CHECK(r.divide(p, wide, ShareRig::nothing()).status == KAOS_LIMIT);
	CHECK(r.status(p, op(KAOS_LEASE_OP_DONE, root)) == KAOS_OK);
	r.reclaim();
	CHECK(r.clear(p, root) && r.clear(p, l) && r.clear(p, wide));
	CHECK(r.all_back());
}

// ---- §4.6, §4.8 --------------------------------------------------------------------------------

KAOS_HOST_TEST(hw_share, k49, MachineBuilder::qemu_virt().cores(1))
{
	ShareRig r(m);
	Party& p = r.driver();
	const uint64_t root = r.lease(p), other = r.lease(p);
	CHECK(r.unconfined(p, root).r1 == 0);
	uint64_t last = 0;
	for (uint32_t i = 0; i < core::hw::kDirectMax; i++) {
		last = r.run(p, op(KAOS_LEASE_OP_STREAM, i % 2 != 0 ? root : other, i)).r1;
		REQUIRE(last != 0);
	}
	const Answer all = r.unconfined(p, root);
	CHECK(all.status == KAOS_OK && all.r1 == core::hw::kDirectMax && all.r2 == 0);
	const Answer more = r.run(p, op(KAOS_LEASE_OP_STREAM, root, 1000));
	CHECK_MSG(more.status == KAOS_LIMIT, "a device that nothing confines is not on the list");
	bool ok = true;
	for (uint32_t i = 0; i < kListed; i++) {
		const kaos_unconfined& u = r.listed(i);
		ok = ok && u.device_id == i && u.stream_koid != 0 && u.lease_koid != 0 &&
		     u.domain_koid == p.d->header.koid && u.pages == 0 && u.flags == 0;
	}
	CHECK(ok);
	CHECK(r.status(p, destroy(last)) == KAOS_NO_RIGHTS); // as any derived object
	CHECK(r.status(p, op(KAOS_LEASE_OP_DESTROY_DERIVED, root, last)) == KAOS_OK);
	r.reclaim();
	CHECK(r.unconfined(p, root, 0).r1 == core::hw::kDirectMax - 1);
	CHECK(r.status(p, op(KAOS_LEASE_OP_STREAM, root, 1000)) == KAOS_OK);
	CHECK(r.run(p, op(KAOS_LEASE_OP_UNCONFINED, root, 8, 1)).status == KAOS_BAD_ADDRESS);
	CHECK(r.all_back());
}

KAOS_HOST_TEST(hw_share, quarantine, MachineBuilder::qemu_virt().cores(1))
{
	ShareRig r(m);
	Party& p = r.driver();
	const uint64_t root = r.lease(p);
	kaos_lease_spec s = ShareRig::nothing();
	s.dma[0] = ShareRig::device(5, 2);
	const uint64_t drv = r.divide(p, root, s).r1;
	const uint64_t mem = r.pages_of(p, 100);
	uint64_t st = r.run(p, op(KAOS_LEASE_OP_STREAM, drv, 5)).r1;
	// Its holder says that the device is quiet: the loans end with it.
	CHECK(r.attach(p, st, mem, 0, 100).status == KAOS_OK);
	const mem::Pfn f = r.frame(p, mem, 50);
	CHECK(r.status(p, op(KAOS_LEASE_OP_DONE, drv)) == KAOS_OK);
	r.reclaim();
	CHECK_MSG(r.loans(f) == 0 && r.unconfined(p, root).r2 == 0,
	          "a driver that was done left something");
	// Nobody says so: the frames stay on loan, though their memory goes.
	const uint64_t drv2 = r.divide(p, root, s).r1;
	const uint64_t koid = r.named(drv2, &p.d->table)->koid;
	st = r.run(p, op(KAOS_LEASE_OP_STREAM, drv2, 5)).r1;
	CHECK(r.attach(p, st, mem, 0, 100).status == KAOS_OK);
	const uint64_t early = r.run(p, op(KAOS_LEASE_OP_STOP_BEGIN, root, 5)).r1;
	CHECK(r.status(p, destroy(drv2)) == KAOS_OK);
	CHECK(r.status(p, destroy(mem)) == KAOS_OK);
	r.reclaim();
	CHECK_MSG(r.loans(f) == 1, "a frame went back while its device may write to it");
	Answer u = r.unconfined(p, root);
	CHECK(u.r1 == 1 && u.r2 == 100);
	CHECK(r.listed(0).flags == KAOS_UNCONFINED_QUARANTINED && r.listed(0).pages == 100 &&
	      r.listed(0).device_id == 5 && r.listed(0).stream_koid == 0 &&
	      r.listed(0).lease_koid == koid && r.listed(0).domain_koid == p.d->header.koid);
	// A stop that was asked for before the death proves nothing.
	CHECK(r.run(p, op(KAOS_LEASE_OP_STOP_PROVED, root, 5, early)).r1 == 0);
	CHECK(r.stopped(p, root, 6) == 0);
	// The device's next driver has a list entry of its own.
	const uint64_t drv3 = r.divide(p, root, s).r1;
	CHECK(r.status(p, op(KAOS_LEASE_OP_STREAM, drv3, 5)) == KAOS_OK);
	CHECK(r.unconfined(p, root).r1 == 2);
	CHECK(r.status(p, op(KAOS_LEASE_OP_STOP_BEGIN, drv3, 7)) == KAOS_OUT_OF_RANGE);
	const uint64_t out = r.k.frames_out;
	CHECK(r.stopped(p, drv3, 5) == 100);
	CHECK_MSG(r.loans(f) == 0 && out - r.k.frames_out >= 100, "a proof freed too little");
	u = r.unconfined(p, root);
	CHECK(u.r1 == 1 && u.r2 == 0);
	// A stream with nothing attached leaves nothing.
	CHECK(r.status(p, destroy(drv3)) == KAOS_OK);
	r.reclaim();
	CHECK(r.unconfined(p, root).r1 == 0);
	CHECK(r.status(p, op(KAOS_LEASE_OP_DONE, root)) == KAOS_OK);
	CHECK(r.status(p, op(KAOS_LEASE_OP_STOP_BEGIN, root, 5)) == KAOS_REVOKED);
	CHECK(r.all_back());
}

// ---- §4.10 -------------------------------------------------------------------------------------

KAOS_HOST_TEST(hw_share, parts, MachineBuilder::qemu_virt().cores(1))
{
	ShareRig r(m);
	Party& p = r.driver();
	const uint64_t root = r.lease(p), power = r.supply(p).r1;
	kaos_lease_spec s = ShareRig::registers(4, 2);
	s.dma[0] = ShareRig::device(3);
	const Answer part = r.offer(p, root, s, std::array{power}, KAOS_LEASE_DIVIDE_PASS_DMA_DIRECT);
	REQUIRE(part.status == KAOS_OK);
	CHECK(r.window(p, root, kMmio + 4 * kPage, 1) == 0);
	const Answer c = r.claim(p, part.r1);
	REQUIRE(c.status == KAOS_OK);
	CHECK(r.claim(p, part.r1).status == KAOS_BUSY);
	CHECK(r.divide(p, c.r1, ShareRig::nothing()).status == KAOS_NO_RIGHTS);
	CHECK(r.status(p, op(KAOS_LEASE_OP_STREAM, c.r1, 3)) == KAOS_OK);
	CHECK(core::hw::lease_of(*r.named(c.r1, &p.d->table)).supply_koid[0] ==
	      r.named(power, &p.d->table)->koid);
	// Its driver dies, and the next one claims it.
	const uint64_t w = r.window(p, c.r1, kMmio + 4 * kPage, 2);
	CHECK(r.map(p, w, 0, 2, kVa).status == KAOS_OK);
	CHECK(r.status(p, destroy(c.r1)) == KAOS_OK);
	r.reclaim();
	CHECK(r.mapped(p, kVa, 2) == 0);
	const uint64_t again = r.claim(p, part.r1).r1;
	CHECK_MSG(again != 0, "a part cannot be claimed again");
	// Its offerer takes it back: the claim goes, and nobody has it again.
	CHECK(r.status(p, destroy(part.r1)) == KAOS_OK);
	r.reclaim();
	CHECK(r.clear(p, again));
	CHECK(r.window(p, root, kMmio + 4 * kPage, 1) != 0);
	// The offerer's own end.
	const uint64_t bus = r.divide(p, root, ShareRig::registers(8, 8)).r1;
	const uint64_t q = r.offer(p, bus, ShareRig::registers(8, 1), {}).r1;
	const uint64_t mine = r.claim(p, q).r1;
	CHECK(r.status(p, op(KAOS_LEASE_OP_END, bus)) == KAOS_BUSY);
	r.reclaim();
	CHECK(r.state(p, mine) == LeaseState::Quiescing);
	CHECK(r.status(p, op(KAOS_LEASE_OP_DONE, mine)) == KAOS_OK);
	r.reclaim();
	CHECK(r.claim(p, q).status == KAOS_REVOKED);
	CHECK(r.status(p, op(KAOS_LEASE_OP_DONE, bus)) == KAOS_OK);
	r.reclaim();
	CHECK(r.clear(p, bus));
	CHECK(r.offer(p, bus, ShareRig::nothing(), {}).status == KAOS_REVOKED);
	CHECK(r.offer(p, root, ShareRig::nothing(), std::array{root}).status == KAOS_BAD_HANDLE);
	CHECK(r.all_back());
}

// ---- §4.9 --------------------------------------------------------------------------------------

KAOS_HOST_TEST(hw_share, supplies, MachineBuilder::qemu_virt().cores(1))
{
	ShareRig r(m);
	Party& p = r.driver();
	Party& plain = r.party();
	CHECK(r.status(plain, user_call(KAOS_SYS_SUPPLY, KAOS_SUPPLY_OP_CREATE, 0, 0, 0)) ==
	      KAOS_NO_RIGHTS);
	const uint64_t root = r.lease(p);
	const uint64_t rail = r.supply(p).r1, clock = r.supply(p, std::array{rail}).r1;
	REQUIRE(rail != 0 && clock != 0);
	CHECK(r.status(p, user_call(KAOS_SYS_SUPPLY, KAOS_SUPPLY_OP_CREATE, 0, 5, 0)) == KAOS_INVALID);
	CHECK(r.supply_op(p, 9, rail).status == KAOS_UNSUPPORTED);
	kaos_lease_spec s = ShareRig::registers(0, 1);
	s.dma[0] = ShareRig::device(1);
	const uint64_t drv = r.divide(p, root, s).r1;
	const uint64_t below = r.divide(p, drv, s).r1;
	const auto bind = [&](uint64_t sup, uint64_t l) {
		return uint32_t(r.supply_op(p, KAOS_SUPPLY_OP_BIND, sup, l).status);
	};
	CHECK(bind(clock, root) == KAOS_INVALID);
	CHECK(bind(clock, drv) == KAOS_OK && bind(clock, drv) == KAOS_OK);
	CHECK(r.supply_op(p, KAOS_SUPPLY_OP_DONE, clock).status == KAOS_BUSY);
	const uint64_t mem = r.pages_of(p, 10);
	const uint64_t st = r.run(p, op(KAOS_LEASE_OP_STREAM, below, 1)).r1;
	CHECK(r.attach(p, st, mem, 0, 10).status == KAOS_OK);
	const uint64_t w = r.window(p, below, kMmio, 1);
	CHECK(r.map(p, w, 0, 1, kVa).status == KAOS_OK);
	const uint64_t set =
	    r.watching(p, rail, uint64_t{KAOS_WS_ENDING} | KAOS_WS_CLEAR | KAOS_WS_PINNED);
	const uint64_t told = r.watching(p, below, KAOS_WS_QUIESCING);
	// The rail's end asks the driver of a device two steps below it, and waits.
	CHECK(r.supply_op(p, KAOS_SUPPLY_OP_END, rail, uint64_t{61} * 1'000'000'000).status ==
	      KAOS_INVALID);
	const Answer e = r.supply_op(p, KAOS_SUPPLY_OP_END, rail);
	CHECK(e.status == KAOS_OK && e.r1 == KAOS_SUPPLY_END_BEGUN);
	r.reclaim();
	CHECK(r.event(p, set) == KAOS_WS_ENDING && r.event(p, told) == KAOS_WS_QUIESCING);
	CHECK(r.supply_state(p, rail) == hwlife::SupplyState::Ending && r.mapped(p, kVa, 1) == 1);
	CHECK(bind(clock, below) == KAOS_REVOKED &&
	      r.supply(p, std::array{rail}).status == KAOS_REVOKED);
	// It does not let go. At the deadline it is severed, and its frames are kept from everybody
	// until the rail is cut.
	r.until(HostKernel::P::now_ns() + 2 * r.k.quiesce_ns);
	r.reclaim();
	CHECK_MSG(r.mapped(p, kVa, 1) == 0 && r.event(p, set) == KAOS_WS_CLEAR,
	          "the end of a supply does not end");
	CHECK(r.supply_op(p, KAOS_SUPPLY_OP_END, rail).r1 == KAOS_SUPPLY_END_CLEAR);
	CHECK(r.loans(r.frame(p, mem, 0)) == 1);
	CHECK(r.supply_op(p, KAOS_SUPPLY_OP_DONE, clock).r1 == 10);
	r.reclaim();
	CHECK_MSG(r.loans(r.frame(p, mem, 0)) == 0, "a cut supply proves nothing");
	CHECK(r.supply_op(p, KAOS_SUPPLY_OP_DONE, rail).status == KAOS_OK);
	CHECK(r.all_back());
}

KAOS_HOST_TEST(hw_share, supply_lives, MachineBuilder::qemu_virt().cores(1))
{
	ShareRig r(m);
	Party& p = r.driver();
	const uint64_t root = r.lease(p);
	const auto bind = [&](uint64_t s, uint64_t l) {
		return uint32_t(r.supply_op(p, KAOS_SUPPLY_OP_BIND, s, l).status);
	};
	// Five on one lease, one of them by way of its parent.
	const uint64_t bus = r.divide(p, root, ShareRig::registers(0, 8)).r1;
	const uint64_t drv = r.divide(p, bus, ShareRig::registers(0, 1)).r1;
	std::array<uint64_t, 5> s{};
	for (uint32_t i = 0; i < 5; i++) {
		s[i] = r.supply(p).r1;
		CHECK(bind(s[i], i == 0 ? bus : drv) == (i < 4 ? KAOS_OK : KAOS_LIMIT));
	}
	CHECK(bind(s[4], bus) == KAOS_LIMIT);
	// A lease that goes leaves its supplies as they were.
	CHECK(r.status(p, destroy(drv)) == KAOS_OK);
	r.reclaim();
	CHECK(r.k.slots_out(Kind::supply_link) == 1);
	CHECK(r.supply_op(p, KAOS_SUPPLY_OP_END, s[1]).r1 == KAOS_SUPPLY_END_BEGUN);
	r.reclaim();
	CHECK(r.supply_state(p, s[1]) == hwlife::SupplyState::Clear);
	// A provider that dies takes what it supplied with it, at once.
	CHECK(r.status(p, destroy(s[0])) == KAOS_OK);
	r.reclaim();
	CHECK_MSG(r.clear(p, bus), "a lease outlives its supply's provider");
	CHECK(r.k.slots_out(Kind::supply) == 4 && r.k.slots_out(Kind::supply_link) == 0);
	// A tree of them, from the middle: the parents live on, and what is below ends.
	const uint64_t a = r.supply(p).r1, b = r.supply(p, std::array{a, s[2]}).r1,
	               c = r.supply(p, std::array{b}).r1;
	const uint64_t l = r.divide(p, root, ShareRig::registers(20, 1)).r1;
	CHECK(bind(c, l) == KAOS_OK);
	CHECK(r.status(p, destroy(b)) == KAOS_OK);
	r.reclaim();
	CHECK(r.clear(p, l) && r.supply_state(p, c) == hwlife::SupplyState::Clear);
	CHECK(r.supply_state(p, a) == hwlife::SupplyState::Live);
	// A handle that is closed ends no supply that others need.
	const uint64_t d = r.supply(p, std::array{a}).r1;
	CHECK(r.status(p, user_call(KAOS_SYS_CAP_CLOSE, a, 0)) == KAOS_OK);
	r.reclaim();
	CHECK_MSG(r.supply_state(p, d) == hwlife::SupplyState::Live, "a needed supply went");
	CHECK(r.all_back());
}

KAOS_HOST_TEST(hw_share, supply_pinned, MachineBuilder::qemu_virt().cores(1))
{
	ShareRig r(m);
	Party& p = r.driver();
	const uint64_t root = r.lease(p), rail = r.supply(p).r1,
	               clock = r.supply(p, std::array{rail}).r1, far = r.supply(p).r1;
	kaos_lease_spec s = ShareRig::registers(0, 1);
	s.flags = KAOS_LEASE_SPEC_PINNED;
	const uint64_t cpu = r.divide(p, root, s).r1;
	CHECK(r.supply_op(p, KAOS_SUPPLY_OP_BIND, clock, cpu).status == KAOS_OK);
	const uint64_t set = r.watching(p, rail, KAOS_WS_PINNED);
	CHECK(r.supply_op(p, KAOS_SUPPLY_OP_END, rail).status == KAOS_OK);
	r.reclaim();
	CHECK(r.event(p, set) == KAOS_WS_PINNED && r.state(p, cpu) == LeaseState::Held);
	CHECK_MSG(r.supply_op(p, KAOS_SUPPLY_OP_DONE, rail).status == KAOS_INVALID,
	          "a foreign processor may lose its supply");
	CHECK(r.supply_op(p, KAOS_SUPPLY_OP_END, clock).r1 == KAOS_SUPPLY_END_PINNED);
	// One below the lease that is bound, gone by the time of the end.
	s.mmio[0] = {kMmio + 8 * kPage, 4};
	s.flags = 0;
	const uint64_t bus = r.divide(p, root, s).r1;
	CHECK(r.supply_op(p, KAOS_SUPPLY_OP_BIND, far, bus).status == KAOS_OK);
	s.flags = KAOS_LEASE_SPEC_PINNED;
	const uint64_t dsp = r.divide(p, bus, s).r1;
	CHECK(r.status(p, destroy(dsp)) == KAOS_OK && r.status(p, destroy(bus)) == KAOS_OK);
	r.reclaim();
	CHECK(r.supply_op(p, KAOS_SUPPLY_OP_END, far).status == KAOS_OK);
	r.reclaim();
	CHECK(r.supply_op(p, KAOS_SUPPLY_OP_DONE, far).status == KAOS_INVALID);
	CHECK(r.all_back());
}

// ---- §4.5.4 ------------------------------------------------------------------------------------

KAOS_HOST_TEST(hw_share, line_polled, MachineBuilder::qemu_virt().cores(1))
{
	ShareRig r(m);
	Party& p = r.driver();
	const uint64_t l = r.lease(p), n = r.run(p, op(KAOS_LEASE_OP_LINE, l, 9)).r1;
	const uint64_t set = r.watching(p, n, KAOS_WS_FIRED);
	const auto count = [&] { return r.run(p, op(KAOS_LEASE_OP_INFO, n)).r2; };
	const auto fire = [&] {
		m.intc().raise_wired(9, true);
		r.settle();
	};
	CHECK(r.status(p, op(KAOS_LEASE_OP_LINE_MASK, n, 2)) == KAOS_INVALID);
	CHECK(r.status(p, op(KAOS_LEASE_OP_LINE_MASK, n, 1)) == KAOS_OK);
	fire();
	CHECK_MSG(count() == 0, "a masked line fired");
	CHECK(r.status(p, op(KAOS_LEASE_OP_ACK, n)) == KAOS_OK);
	r.settle();
	CHECK_MSG(count() == 0, "an ACK opened a line that is polled");
	CHECK(r.status(p, op(KAOS_LEASE_OP_LINE_MASK, n, 0)) == KAOS_OK);
	r.settle();
	CHECK_MSG(count() == 1 && r.event(p, set) == KAOS_WS_FIRED, "what came meanwhile is lost");
	// Opened while it has fired: that is still the ACK's to do.
	CHECK(r.status(p, op(KAOS_LEASE_OP_LINE_MASK, n, 1)) == KAOS_OK &&
	      r.status(p, op(KAOS_LEASE_OP_LINE_MASK, n, 0)) == KAOS_OK);
	r.settle();
	CHECK(count() == 1);
	CHECK(r.status(p, op(KAOS_LEASE_OP_ACK, n)) == KAOS_OK);
	r.settle();
	CHECK(count() == 2);
	m.intc().lower_wired(9);
	// No oftener than once in 10 ms.
	constexpr uint64_t kMs = 1'000'000;
	CHECK(r.status(p, op(KAOS_LEASE_OP_LINE_MODERATE, n, 1000 * kMs + 1)) == KAOS_INVALID);
	CHECK(r.status(p, op(KAOS_LEASE_OP_LINE_MODERATE, n, 10 * kMs)) == KAOS_OK);
	CHECK(r.status(p, op(KAOS_LEASE_OP_ACK, n)) == KAOS_OK);
	r.until(HostKernel::P::now_ns() + 20 * kMs);
	const uint64_t before = count();
	fire();
	CHECK_MSG(count() == before + 1, "the first after a quiet time waits");
	const uint64_t t0 = r.run(p, op(KAOS_LEASE_OP_INFO, n)).r1;
	CHECK(r.status(p, op(KAOS_LEASE_OP_ACK, n)) == KAOS_OK);
	r.settle();
	CHECK_MSG(count() == before + 1 || HostKernel::P::now_ns() >= t0 + 10 * kMs,
	          "a moderated line fired at once");
	r.until(t0 + 12 * kMs);
	CHECK_MSG(count() == before + 2, "a moderated line stays shut");
	CHECK(r.run(p, op(KAOS_LEASE_OP_INFO, n)).r1 >= t0 + 10 * kMs);
	// Its end while it is held shut.
	CHECK(r.status(p, op(KAOS_LEASE_OP_ACK, n)) == KAOS_OK);
	CHECK(r.status(p, op(KAOS_LEASE_OP_DONE, l)) == KAOS_OK);
	CHECK(r.status(p, op(KAOS_LEASE_OP_LINE_MASK, n, 0)) == KAOS_REVOKED);
	CHECK(r.status(p, op(KAOS_LEASE_OP_LINE_MODERATE, n, 0)) == KAOS_REVOKED);
	CHECK(r.all_back());
}
