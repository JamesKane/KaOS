// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The core's interrupt side on Crucible-Host's PLIC (LLD-01.4 §8): core::intc::Intc, the code the
// kernel runs, over the machine's lines and IPIs. The test plays the Line objects (LLD-02.6).
//
//   level_plic      once until the ACK, again after it    control: line_mask does nothing
//   level_aia       the same on an APLIC and an IMSIC    control: an ACK that does not look again
//   identities      each core has its own; IPIs are one of them; what no line has is a stray
//   edge_coalesce   three edges while fired, one event    control: an event for every claim
//   timestamp       the entry's clock, shared             control: the clock read at the event
//   route_spread    8 lines on 4 cores, 2 each            control: every line to core 0
//   budget          40 lines take two entries: 32, then 8
//   bind_unbind     one holder; out of range; no event after the end; the slot is reusable
//   messages        a device that sends its identity: held until the ACK, from any core; its quota
//   ipi_kinds       every pair of cores, every kind, and kinds that merge in one interrupt
#include "../support/host_test.hpp"

#include <algorithm>
#include <intc/intc.hpp>
#include <kaos/sync/native_world.hpp>
#include <vector>

namespace in = kaos::core::intc;
using in::u32;
using in::u64;
using kaos::crucible::host::Cause;
using kaos::crucible::host::Delivery;
using kaos::crucible::host::HostMachine;
using kaos::crucible::host::Ipi;
using kaos::crucible::host::MachineBuilder;

namespace {

struct Event {
	u32 source, core;
	u64 stamp;
};

struct HostIntcPlatform {
	using W = kaos::sync::NativeWorld;
	explicit HostIntcPlatform(HostMachine& mm) : m(mm) {}
	HostMachine& m;
	in::CoreIntc cores[8] = {};
	u64 started_mask = 1;
	std::vector<Event> events;
	std::vector<u32> coalesced = std::vector<u32>(64);
	u64 kicks[8] = {}, answers[8] = {}, stops[8] = {};
	u64 step_ns = 0; // the clock moves this much at every claim
	const char* wrong = nullptr;
	const in::LineSlot* slots = nullptr;
	bool aia = false;
	in::u16 maps[8][in::EIID_COUNT] = {};

	in::CoreIntc& intc(u32 i) { return cores[i]; }
	u32 self() { return m.current_core(); }
	u64 started() { return started_mask; }
	u64 now_ns() { return m.clock().now_ns(); }
	void lock() {}
	void unlock() {}
	u32 claim()
	{
		m.clock().advance(step_ns);
		const u32 s = m.claim().value_or(0);
		if (!aia || s == 0) {
			return s;
		}
		return (s >> 31) != 0 ? s & 0xFFFF : slots[s].eiid; // a message's own; or its line's
	}
	void line_complete(u32 s)
	{
		if (!aia) {
			m.complete(s);
		}
	}
	void line_mask([[maybe_unused]] u32 s)
	{
#if !defined(KAOS_INTC_FLAW_NO_MASK)
		m.line_mask(s);
#endif
	}
	void line_unmask(u32 s)
	{
#if defined(KAOS_INTC_FLAW_NO_REPEND)
		m.intc().unmask(s, false);
#else
		m.line_unmask(s);
#endif
	}
	void line_route(u32 s, u32 core, in::u16) { m.line_route(s, core); }
	void line_unroute(u32, u32) {}
	void bad_source(u32) { wrong = "a source the facts do not know"; }
	void line_fired(in::LineSlot& l, u64 stamp)
	{
#if defined(KAOS_INTC_FLAW_LATE_STAMP)
		stamp = now_ns();
#endif
		if (in::fire(l)) {
			events.push_back({l.source, self(), stamp});
		}
	}
	void raise_ipi(u64 mask) { m.send_ipi(mask, Ipi::kick); }
	void clear_ipi() {}
	void answer_remote() { answers[self()]++; }
	void note_kick() { kicks[self()]++; }
	void stop_core() { stops[self()]++; }
};

struct Rig {
	HostIntcPlatform p;
	std::vector<in::LineSlot> slots = std::vector<in::LineSlot>(64);
	in::Intc<HostIntcPlatform> intc{p, slots.data()};

	Rig(HostMachine& m, u32 cores, u32 ids = 255) : p(m)
	{
		(void)m.boot();
		m.on_core(0, [&] {
			for (u32 c = 1; c < cores; c++) {
				(void)m.start_core(c, [](std::uint32_t) {});
			}
		});
		p.started_mask = (u64(1) << cores) - 1;
		intc.init(63);
		p.slots = slots.data();
		p.aia = m.config().intc == kaos::crucible::host::Intc::aia;
		for (u32 c = 0; c < cores && p.aia; c++) {
			p.cores[c].eiid_map = p.maps[c];
			p.cores[c].eiids = ids;
		}
		m.set_upcall([this](std::uint32_t, const Delivery& d) {
			if (d.cause == Cause::interrupt) {
				intc.take_lines();
			} else if (d.cause == Cause::ipi) {
				intc.take_ipi();
			}
		});
	}
	u32 bind(u32 s)
	{
		u32 core = ~0u;
		p.m.on_core(0, [&] {
			if (intc.bind(s, s, 1, core) != in::Status::ok) {
				core = ~0u;
			}
		});
		return core;
	}
};

// Delivers until nothing is left, at most `most` deliveries on each core.
void drain(HostMachine& m, u32 cores, u32 most = 100)
{
	for (u32 n = 0; n < most; n++) {
		bool any = false;
		for (u32 c = 0; c < cores; c++) {
			any = m.deliver_one(c) || any;
		}
		if (!any) {
			return;
		}
	}
}

} // namespace

void level(HostMachine& m, kaos::ktest::Context& kt_)
{
	Rig r{m, 1};
	REQUIRE(r.bind(10) == 0);
	m.intc().raise_wired(10, true);
	drain(m, 1, 4);
	CHECK(r.p.events.size() == 1);
	CHECK_MSG(r.p.cores[0].claims == 1, "a level line was claimed again before its ACK");
	m.on_core(0, [&] { r.intc.ack(10); });
	drain(m, 1, 4);
	CHECK_MSG(r.p.events.size() == 2, "a level still raised at its ACK never fired again");
	m.intc().lower_wired(10);
	m.on_core(0, [&] { r.intc.ack(10); });
	drain(m, 1, 4);
	CHECK(r.p.events.size() == 2);
	CHECK(r.p.cores[0].stray == 0 && r.p.wrong == nullptr);
	CHECK(m.check_lines().empty());
}
KAOS_HOST_TEST(intc, level_plic, MachineBuilder::qemu_virt().cores(1))
{
	level(m, kt_);
}
KAOS_HOST_TEST(intc, level_aia, MachineBuilder::k3().cores(1))
{
	level(m, kt_);
}

KAOS_HOST_TEST(intc, identities, MachineBuilder::k3().cores(2))
{
	Rig r{m, 2, 4}; // room for two lines a core
	for (u32 s = 1; s <= 4; s++) {
		REQUIRE(r.bind(s) == (s - 1) % 2);
		CHECK(r.slots[s].eiid == in::EIID_FIRST + (s - 1) / 2);
	}
	u32 c = 0;
	m.on_core(0, [&] { CHECK(r.intc.bind(5, 5, 1, c) == in::Status::limit); });
	m.intc().raise_wired(4, false);
	m.intc().raise_wired(1, false);
	drain(m, 2, 4);
	REQUIRE(r.p.events.size() == 2);
	CHECK(r.p.events[0].source == 1 && r.p.events[0].core == 0);
	CHECK(r.p.events[1].source == 4 && r.p.events[1].core == 1);
	// An end gives its identity back, and only that; what is sent to it then is nobody's.
	m.on_core(0, [&] {
		r.intc.kill(2);
		r.intc.unbind(2);
	});
	m.intc().raise_msi(in::EIID_FIRST, 1);
	m.intc().raise_msi(200, 1);
	drain(m, 2, 4);
	CHECK(r.p.events.size() == 2 && r.p.cores[1].stray == 2);
	REQUIRE(r.bind(5) == 1);
	CHECK(r.slots[5].eiid == in::EIID_FIRST);
	in::ipi_post<HostIntcPlatform::W>(&r.p.cores[1].ipi_kinds, in::IpiKind::Kick);
	m.intc().raise_msi(in::EIID_IPI, 1);
	drain(m, 2, 4);
	CHECK(r.p.kicks[1] == 1 && r.p.cores[1].stray == 2);
}

KAOS_HOST_TEST(intc, edge_coalesce, MachineBuilder::qemu_virt().cores(1))
{
	Rig r{m, 1};
	REQUIRE(r.bind(7) == 0);
	const auto edge = [&] {
		m.intc().raise_wired(7, false);
#if defined(KAOS_INTC_FLAW_NO_COALESCE)
		m.on_core(0, [&] { r.intc.ack(7); }); // no Fired state: every claim is an event
#endif
		drain(m, 1, 4);
	};
	m.intc().raise_wired(7, false);
	drain(m, 1, 4);
	edge();
	edge();
	CHECK_MSG(r.p.events.size() == 1,
	          r.p.events.size() == 3 ? "three edges gave 3 events" : "three edges gave 2 events");
	m.on_core(0, [&] { r.intc.ack(7); });
	drain(m, 1, 4);
	CHECK(r.p.events.size() == 2); // the gateway held one of them
}

KAOS_HOST_TEST(intc, timestamp, MachineBuilder::qemu_virt().cores(1))
{
	Rig r{m, 1};
	REQUIRE(r.bind(3) == 0 && r.bind(4) == 0);
	m.clock().advance(5'000'000);
	r.p.step_ns = 1'000'000;
	const u64 at = m.clock().now_ns();
	m.intc().raise_wired(3, true);
	m.intc().raise_wired(4, true);
	REQUIRE(m.deliver_one(0));
	REQUIRE(r.p.events.size() == 2);
	CHECK_MSG(r.p.events[0].stamp == at && r.p.events[1].stamp == at,
	          "the event's stamp is not the entry's");
}

KAOS_HOST_TEST(intc, route_spread, MachineBuilder::qemu_virt().cores(4))
{
	Rig r{m, 4};
	u32 on[4] = {};
	u32 core_of[9] = {};
	for (u32 s = 1; s <= 8; s++) {
		core_of[s] = r.bind(s);
		REQUIRE(core_of[s] < 4);
		on[core_of[s]]++;
	}
	CHECK_MSG(on[0] == 2 && on[1] == 2 && on[2] == 2 && on[3] == 2, "lines are not spread");
	for (u32 s = 1; s <= 8; s++) {
		m.intc().raise_wired(s, true);
	}
	drain(m, 4, 4);
	CHECK(r.p.events.size() == 8);
	for (const Event& e : r.p.events) {
		CHECK(e.core == core_of[e.source]);
	}
}

KAOS_HOST_TEST(intc, budget, MachineBuilder::qemu_virt().cores(1))
{
	Rig r{m, 1};
	for (u32 s = 1; s <= 40; s++) {
		REQUIRE(r.bind(s) == 0);
		m.intc().raise_wired(s, true);
	}
	REQUIRE(m.deliver_one(0));
	CHECK(r.p.events.size() == in::CLAIM_BUDGET);
	REQUIRE(m.deliver_one(0));
	CHECK(r.p.events.size() == 40);
	CHECK(!m.deliver_one(0));
}

KAOS_HOST_TEST(intc, bind_unbind, MachineBuilder::qemu_virt().cores(2))
{
	Rig r{m, 2};
	REQUIRE(r.bind(5) == 0);
	m.on_core(0, [&] {
		u32 c = 0;
		CHECK(r.intc.bind(5, 9, 1, c) == in::Status::busy);
		CHECK(r.intc.bind(0, 9, 1, c) == in::Status::out_of_range);
		CHECK(r.intc.bind(64, 9, 1, c) == in::Status::out_of_range);
		r.intc.ack(5); // an ACK of a line that has not fired changes nothing
	});
	m.on_core(0, [&] {
		r.intc.kill(5);
		r.intc.unbind(5);
	});
	CHECK(r.p.cores[0].lines_bound == 0);
	m.intc().raise_wired(5, true);
	drain(m, 2, 4);
	CHECK(r.p.events.empty());
	REQUIRE(r.bind(6) == 0); // core 0 has none again
	REQUIRE(r.bind(5) == 1); // and the slot serves another line, on the emptier core
	drain(m, 2, 4);
	REQUIRE(r.p.events.size() == 1);
	CHECK(r.p.events[0].core == 1);
}

KAOS_HOST_TEST(intc, ipi_kinds, MachineBuilder::qemu_virt().cores(4))
{
	Rig r{m, 4};
	for (u32 from = 0; from < 4; from++) {
		for (u32 to = 0; to < 4; to++) {
			if (from == to) {
				continue;
			}
			const u64 k = r.p.kicks[to], a = r.p.answers[to], s = r.p.stops[to];
			m.on_core(from, [&] {
				r.intc.send_ipi(u64(1) << to, in::IpiKind::Kick);
				r.intc.send_ipi(u64(1) << to, in::IpiKind::Shootdown);
				r.intc.send_ipi(u64(1) << to, in::IpiKind::IcacheSync);
				r.intc.send_ipi(u64(1) << to, in::IpiKind::Stop);
			});
			drain(m, 4, 8);
			// The first interrupt took all four; one answer serves both mailbox kinds.
			CHECK(r.p.kicks[to] == k + 1 && r.p.answers[to] == a + 1 && r.p.stops[to] == s + 1);
			CHECK(r.p.cores[to].ipi_kinds == 0);
		}
	}
}

// §4.9: a device that writes its identity itself. Which identities are on is each core's own to
// say, so another core's word waits for its interrupt.
struct MsiPlatform : HostIntcPlatform {
	using HostIntcPlatform::HostIntcPlatform;
	in::Intc<MsiPlatform>* intc_of = nullptr;
	u64 off[8] = {}, asked[8] = {}; // by identity, of the first 64
	std::vector<u32> held[8];       // sent while they were off

	void msi_mask([[maybe_unused]] u32 core, [[maybe_unused]] u32 id)
	{
#if !defined(KAOS_INTC_FLAW_MSI_NO_MASK) // messages' control
		ask(core, asked[core] | u64(1) << id);
#endif
	}
	void msi_unmask(u32 core, u32 id) { ask(core, asked[core] & ~(u64(1) << id)); }
	void ask(u32 core, u64 to)
	{
		asked[core] = to;
		if (core == self()) {
			msi_sync();
		} else {
			intc_of->send_ipi(u64(1) << core, in::IpiKind::Msi);
		}
	}
	void msi_sync()
	{
		const u32 c = self();
		off[c] = asked[c];
		std::vector<u32> now;
		std::swap(now, held[c]);
		for (const u32 id : now) {
			send(c, id);
		}
	}
	// The device's write: one pending bit an identity.
	void send(u32 core, u32 id)
	{
		if ((off[core] >> id & 1) == 0) {
			m.intc().raise_msi(id, core);
		} else if (std::ranges::find(held[core], id) == held[core].end()) {
			held[core].push_back(id);
		}
	}
};

KAOS_HOST_TEST(intc, messages, MachineBuilder::k3().cores(2))
{
	Rig r{m, 2, 7}; // whose handler is not the one used below
	MsiPlatform p{m};
	std::vector<in::LineSlot> msi(size_t{2} * in::EIID_COUNT);
	in::Intc<MsiPlatform> intc{p, r.slots.data()};
	p.intc_of = &intc;
	p.started_mask = 3;
	p.aia = true;
	p.slots = r.slots.data();
	for (u32 c = 0; c < 2; c++) {
		p.cores[c].eiid_map = p.maps[c];
		p.cores[c].eiids = in::EIID_FIRST + 2; // three a core
	}
	m.set_upcall([&](std::uint32_t, const Delivery& d) {
		if (d.cause == Cause::interrupt) {
			intc.take_lines();
		} else if (d.cause == Cause::ipi) {
			intc.take_ipi();
		}
	});
	u32 core = 0, s = 0;
	const auto on = [&](u32 c, auto&& what) { m.on_core(c, what); };
	on(0, [&] { CHECK(intc.bind_msi(1, 1, 1, core, s) == in::Status::unsupported); });
	for (in::LineSlot& l : msi) {
		l.core = in::NO_CORE;
	}
	intc.init_msi(msi.data());
	on(0, [&] {
		CHECK(intc.bind_msi(2, 1, 1, core, s) == in::Status::out_of_range);
		REQUIRE(intc.bind_msi(1, 1, 1, core, s) == in::Status::ok);
	});
	CHECK(core == 1 && in::is_msi(s) && intc.slot(s).source == s);
	const u32 id = intc.slot(s).eiid;
	CHECK((s & 0x7FF) == id && id == in::EIID_FIRST);
	p.send(1, id);
	drain(m, 2);
	REQUIRE(p.events.size() == 1);
	CHECK(p.events[0].source == s && p.events[0].core == 1);
	// Until the ACK it is held, however often it comes; and the ACK is another core's.
	p.send(1, id);
	p.send(1, id);
	drain(m, 2);
	CHECK_MSG(p.events.size() == 1 && p.cores[1].stray == 0, "a message was taken before its ACK");
	on(0, [&] { intc.ack(s); });
	drain(m, 2);
	CHECK_MSG(p.events.size() == 2, "a message that came before the ACK is lost");
	// Masked by its holder: an ACK does not open it.
	on(0, [&] {
		intc.mask(s);
		intc.ack(s, false);
	});
	drain(m, 2);
	p.send(1, id);
	drain(m, 2);
	CHECK(p.events.size() == 2);
	on(0, [&] { intc.open(s); });
	drain(m, 2);
	CHECK(p.events.size() == 3);
	// Every identity of a core, and then no more; a wired line shares them.
	u32 more[3] = {};
	on(1, [&] {
		REQUIRE(intc.bind_msi(1, 2, 1, core, more[0]) == in::Status::ok);
		REQUIRE(intc.bind_msi(1, 3, 1, core, more[1]) == in::Status::ok);
		CHECK(intc.bind_msi(1, 4, 1, core, more[2]) == in::Status::limit);
		CHECK(intc.bind_msi(in::kAnyCore, 4, 1, core, more[2]) == in::Status::ok && core == 0);
	});
	// Its end: what the device sends then goes nowhere, and the identity serves another.
	on(0, [&] {
		intc.kill(s);
		intc.unbind(s);
	});
	drain(m, 2);
	p.send(1, id);
	drain(m, 2);
	CHECK(p.events.size() == 3 && p.cores[1].stray == 0);
	u32 again = 0;
	on(0, [&] { CHECK(intc.bind_msi(1, 5, 1, core, again) == in::Status::ok); });
	CHECK(again == s);
	CHECK(p.wrong == nullptr);
}
