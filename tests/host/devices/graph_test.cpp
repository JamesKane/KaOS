// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The device graph (LLD-05.1 §8). `graph_test --suite graph --case trees` compares with the written
// tables in golden/; KAOS_GRAPH_WRITE=1 writes them, to be read before they are committed.
#include "../support/fdt_builder.hpp"
#include "graph_rig.hpp"

#include <algorithm>
#include <kaos/devices/provider.h>
#include <kaos/ktest/ktest.hpp>
#include <random>

using namespace kaos::test;

namespace {

constexpr const char* kHere = KAOS_SOURCE "/tests/host/devices/";

std::vector<uint8_t> dtb(const std::string& name)
{
	const std::string s = slurp(KAOS_SOURCE "/tests/data/dtb/" + name + ".dtb");
	return {s.begin(), s.end()};
}
std::string drivers()
{
	return slurp(std::string(kHere) + "drivers.txt");
}

// A machine of the test's: a PLIC, and what `body` puts under /soc.
template <class Body> std::vector<uint8_t> machine(Body body)
{
	FdtBuilder b;
	b.begin("").u32s("#address-cells", {2}).u32s("#size-cells", {2});
	b.begin("soc").u32s("#address-cells", {1}).u32s("#size-cells", {1}).empty("ranges");
	b.u32s("interrupt-parent", {1});
	b.begin("plic").str("compatible", {"riscv,plic0"}).u32s("phandle", {1});
	b.u32s("#interrupt-cells", {1}).empty("interrupt-controller").end();
	body(b);
	b.end().end();
	return b.finish();
}
// The device `name`: driver `d`, a page of its own, its clocks by phandle.
FdtBuilder& device(FdtBuilder& b, const std::string& name, const std::string& d, uint32_t phandle,
                   std::initializer_list<uint32_t> clocks = {})
{
	b.begin(name)
	    .str("compatible", {d})
	    .u32s("reg", {phandle << 12, 0x100})
	    .u32s("phandle", {phandle});
	b.u32s("#clock-cells", {0});
	if (clocks.size() != 0) {
		b.u32s("clocks", clocks);
	}
	return b;
}
constexpr const char* kAny = "driver a\nimage a\nmatch compatible a\nprovides clocks\n"
                             "driver b\nimage b\nmatch compatible b\n"
                             "driver dma\nimage d\nmatch compatible dma\ndma yes\nclass block\n"
                             "driver all\nimage f\nmatch compatible all\nfamily yes\n";

void run_all(Devices& d, std::mt19937& rng, std::vector<uint32_t>& started)
{
	for (;;) {
		std::vector<uint32_t> ready;
		for (uint32_t i = d.graph.next_ready(kNone); i != kNone; i = d.graph.next_ready(i)) {
			ready.push_back(i);
		}
		if (ready.empty()) {
			return;
		}
		const uint32_t i = ready[rng() % ready.size()];
		started.push_back(i);
		d.graph.set(i, State::Running);
	}
}

} // namespace

KTEST_CASE(graph, trees)
{
	const std::map<uint64_t, uint32_t> slots = {
	    {0x1000'8000, 2}, {0x1000'7000, 1}, {0x1000'1000, 4}};
	for (const char* name : {"k1-orangepi-rv2", "k3-com260-ifx", "k3-vendor-pico-itx",
	                         "qemu-virt-aia-4", "qemu-virt-plic-4", "rv2-uboot-control"}) {
		const Devices d(dtb(name), drivers(), slots);
		const std::string got = d.picture(),
		                  file = std::string(kHere) + "golden/" + name + ".graph";
		if (std::getenv("KAOS_GRAPH_WRITE") != nullptr) { // NOLINT(concurrency-mt-unsafe)
			std::ofstream(file) << got;
		}
		CHECK_MSG(got == slurp(file), name);
	}
}

KTEST_CASE(graph, match)
{
	// The strings of `compatible` in their order: an exact name beats a general one.
	const Devices d(
	    machine([](FdtBuilder& b) { b.begin("x@10").str("compatible", {"new", "b", "a"}).end(); }),
	    kAny);
	REQUIRE(d.graph.parts() == 1);
	CHECK(d.name(0) == "b");
}

KTEST_CASE(graph, order)
{
	// Any order in which the drivers get ready starts the same ones, each after what it needs.
	std::vector<uint32_t> all;
	for (uint32_t seed = 0; seed < 200; seed++) {
		std::mt19937 rng(seed);
		Devices d(dtb("k1-orangepi-rv2"), drivers());
		std::vector<uint32_t> started;
		bool late = false;
		run_all(d, rng, started);
		for (size_t i = 0; i < started.size(); i++) {
			for (const uint32_t p : d.graph.part(started[i]).providers) {
				late = late || std::find(started.begin(), started.begin() + ptrdiff_t(i), p) ==
				                   started.begin() + ptrdiff_t(i);
			}
		}
		CHECK_MSG(!late, "a driver before what it needs");
		CHECK(d.graph.storage_settled());
		std::sort(started.begin(), started.end());
		all = seed == 0 ? started : all;
		CHECK(started == all && started.size() == d.graph.parts());
	}
}

KTEST_CASE(graph, stuck)
{
	const Devices d(machine([](FdtBuilder& b) {
		                device(b, "a@10", "a", 0x10).end();
		                device(b, "none@11", "nobody", 0x11).end();
		                device(b, "off@12", "a", 0x12).str("status", {"disabled"}).end();
		                device(b, "needs-none@13", "a", 0x13, {0x11}).end();
		                device(b, "needs-off@14", "b", 0x14, {0x10, 0x12}).end();
		                device(b, "above@15", "b", 0x15, {0x10, 0x13}).end();
		                device(b, "one@16", "a", 0x16, {0x18}).end(); // a circle of three
		                device(b, "two@17", "a", 0x17, {0x16}).end();
		                device(b, "three@18", "a", 0x18, {0x17, 0x10}).end();
		                device(b, "after@19", "b", 0x19, {0x18}).end();
		                device(b, "good@1a", "b", 0x1A, {0x10}).end();
	                }),
	                kAny);
	const auto is = [&](const char* path, State state, uint8_t why, const char* culprit) {
		const uint32_t i = d.at(std::string("/soc/") + path);
		REQUIRE(i != kNone);
		const Part& p = d.graph.part(i);
		CHECK_MSG(p.state == state && p.why == why, path);
		CHECK_MSG(culprit == nullptr ? p.culprit == kNone
		                             : d.path(p.culprit) == std::string("/soc/") + culprit,
		          path);
	};
	is("a@10", State::Waiting, 0, nullptr);
	is("needs-none@13", State::Stuck, KAOS_WHY_NO_PROVIDER, "none@11");
	is("needs-off@14", State::Stuck, KAOS_WHY_PROVIDER_DISABLED, "off@12");
	is("above@15", State::Stuck, KAOS_WHY_PROVIDER_STUCK, "needs-none@13");
	is("one@16", State::Stuck, KAOS_WHY_CIRCLE, "three@18");
	is("three@18", State::Stuck, KAOS_WHY_CIRCLE, "two@17");
	is("after@19", State::Stuck, KAOS_WHY_CIRCLE, "three@18");
	is("good@1a", State::Waiting, 0, nullptr);

	std::string other;
	State s{};
	for (uint32_t i = d.graph.next_other(0, s); i != kNone; i = d.graph.next_other(i + 1, s)) {
		other += d.path(d.graph.offset(i)) + (s == State::Disabled ? " off;" : ";");
	}
	CHECK(other == "/soc/plic;/soc/none@11;/soc/off@12 off;");
}

KTEST_CASE(graph, failed)
{
	// A provider that has failed: who runs goes on, and is stuck when it would start again.
	Devices d(machine([](FdtBuilder& b) {
		          device(b, "a@10", "a", 0x10).end();
		          device(b, "b@11", "b", 0x11, {0x10}).end();
		          device(b, "b@12", "b", 0x12, {0x10}).end();
	          }),
	          kAny);
	CHECK(d.graph.next_ready(kNone) == 0 && d.graph.next_ready(0) == kNone);
	d.graph.set(0, State::Running);
	CHECK(d.graph.next_ready(kNone) == 1 && d.graph.next_ready(1) == 2);
	d.graph.set(1, State::Running);
	const auto runs = [](State s) { return s == State::Running; };
	CHECK(d.graph.needed(0, runs) && !d.graph.needed(1, runs));
	d.graph.set(0, State::Failed, KAOS_WHY_ENDS);
	CHECK(d.graph.part(1).state == State::Running && d.graph.part(2).state == State::Stuck);
	d.graph.set(1, State::Cleaning);
	d.graph.set(1, State::Waiting);
	CHECK(d.graph.part(1).state == State::Stuck && d.graph.part(1).why == KAOS_WHY_PROVIDER_FAILED);
	d.graph.set(0, State::Running); // it stays so until the next start of the machine
	CHECK(d.graph.part(0).state == State::Failed);
}

KTEST_CASE(graph, pages)
{
	const auto at = [](FdtBuilder& b, const char* name, const char* d, uint32_t reg,
	                   uint32_t size) {
		return &b.begin(name)
		            .str("compatible", {d})
		            .u32s("reg", {reg, size})
		            .u32s("interrupts", {reg >> 8});
	};
	const Devices d(machine([&](FdtBuilder& b) {
		                at(b, "one@10000", "a", 0x10000, 0x100)->end();
		                at(b, "two@10100", "a", 0x10100, 0x100)->end();
		                at(b, "off@10200", "a", 0x10200, 0x100)->str("status", {"disabled"}).end();
		                at(b, "other@10f00", "b", 0x10F00, 0x100)->end();
		                at(b, "left@20000", "a", 0x20000, 0x1000)->end();
		                at(b, "right@22000", "a", 0x22000, 0x1000)->end();
		                at(b, "both@20800", "a", 0x20800, 0x2000)->end(); // they become one
		                at(b, "f@40000", "all", 0x40000, 0x1000)->end();
		                at(b, "f@50000", "all", 0x50000, 0x1001)->end();
	                }),
	                kAny);
	REQUIRE(d.graph.parts() == 4);
	const Part &one = d.graph.part(0), &other = d.graph.part(1), &three = d.graph.part(2),
	           &family = d.graph.part(3);
	CHECK(one.instances.size() == 2 && one.spec.mmio[0].pages == 1 && one.spec.mmio[1].pages == 0);
	CHECK(one.instances[1].number == 1 && one.spec.wires[0].first == 0x100 &&
	      one.spec.wires[0].count == 2);
	CHECK(other.state == State::Failed && other.why == KAOS_WHY_SHARED_PAGE);
	CHECK(three.instances.size() == 3 && three.spec.mmio[0].base == 0x20000 &&
	      three.spec.mmio[0].pages == 3);
	CHECK(three.instances[0].number == 3); // the disabled one counts
	CHECK(family.instances.size() == 2 && family.spec.mmio[1].base == 0x50000 &&
	      family.spec.mmio[1].pages == 2);
}

KTEST_CASE(graph, reach)
{
	const auto bus = [](FdtBuilder& b, const char* name, std::initializer_list<uint32_t> dma) {
		b.begin(name).u32s("#address-cells", {1}).u32s("#size-cells", {1}).empty("ranges");
		b.u32s("dma-ranges", dma);
	};
	const Devices d(
	    machine([&](FdtBuilder& b) {
		    // Bus addresses from 0 are 0x8000'0000 above, and there twice as high.
		    bus(b, "outer", {0x8000'0000, 0x4000'0000, 0x1000'0000});
		    bus(b, "inner", {0, 0x8000'0000, 0x0800'0000, 0x1000'0000, 0x8C00'0000, 0x0800'0000});
		    device(b, "d@10", "dma", 0x10).empty("dma-noncoherent").end();
		    b.end().end();
		    bus(b, "three",
			    {0x3000, 0x7000, 0x1000, 0x1000, 0x5000, 0x1000, 0x2000, 0x1000, 0x1000});
		    device(b, "d@11", "dma", 0x11).end();
		    b.end();
		    device(b, "d@12", "dma", 0x12).end();
		    bus(b, "nothing", {0x9000'0000, 0, 0x1000});
		    bus(b, "below", {0, 0, 0x1000});
		    device(b, "d@13", "dma", 0x13).end();
		    b.end().end();
	    }),
	    kAny);
	const kaos_dma_id& two = d.graph.part(0).spec.dma[0];
	CHECK(two.first == 0x10 && two.count == 1 && two.flags == 0 && two.nwin == 2);
	CHECK(two.win[0].phys_lo == 0x4000'0000 && two.win[0].phys_hi == 0x47FF'FFFF &&
	      two.win[0].bus_offset == 0x4000'0000);
	CHECK(two.win[1].phys_lo == 0x4C00'0000 && two.win[1].phys_hi == 0x4FFF'FFFF &&
	      two.win[1].bus_offset == 0x3C00'0000);
	const kaos_dma_id& three = d.graph.part(1).spec.dma[0];
	CHECK(three.flags == KAOS_DMA_COHERENT && three.nwin == 2);
	CHECK(three.win[0].phys_lo == 0x1000 && three.win[1].phys_lo == 0x5000);
	const kaos_dma_id& all = d.graph.part(2).spec.dma[0];
	CHECK(all.nwin == 1 && all.win[0].phys_lo == 0 && all.win[0].phys_hi == ~uint64_t{0});
	CHECK(d.graph.part(3).state == State::Failed && d.graph.part(3).why == KAOS_WHY_BAD_TREE);
}

KTEST_CASE(graph, block)
{
	Devices d(dtb("k1-orangepi-rv2"), drivers());
	const uint32_t i = d.at("/soc/storage-bus/mmc@d4280000");
	REQUIRE(i != kNone);
	std::vector<uint64_t> to(512);
	const auto out = std::as_writable_bytes(std::span(to));
	const size_t n = d.graph.block(i, 7, out);
	const auto* const h = reinterpret_cast<const kaos_device_header*>(to.data());
	const Part& p = d.graph.part(i);
	CHECK(n == h->total && h->start_number == 7 && h->driver_flags == KAOS_DRIVER_DMA);
	CHECK(h->instances == 1 && h->feeds == p.feeds.size() && h->inputs == p.inputs.size());
	const auto* const in = reinterpret_cast<const kaos_device_input*>(out.data() + n) - h->inputs;
	CHECK(in[0].kind == p.inputs[0].kind && in[0].node == p.instances[0].tree_offset);
	CHECK(d.graph.block(i, 7, out.first(n - 1)) == 0);
	uint32_t instance = 0, index = 0;
	CHECK(d.graph.find_stream(0xD4280, instance) == i && instance == 0);
	CHECK(d.graph.find_stream(0xD4283, instance) == kNone);
	CHECK(d.graph.feed_owner(p.first_feed + 1, index) == i && index == 1);
	CHECK(d.graph.feed_owner(d.graph.feeds(), index) == kNone);
}
