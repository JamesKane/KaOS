// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `drivertable.tree` (LLD-05.3 §8): the product's own table, as mkimage made it, over the trees of
// the machines. Each device that has a driver so far is here; a driver's item adds its lines.
#include "graph_rig.hpp"

#include <algorithm>
#include <kaos/ktest/ktest.hpp>

using namespace kaos::test;

namespace {

struct Machine {
	const char* tree;
	std::map<uint64_t, uint32_t> virtio;          // what is behind a page
	std::map<std::string, std::string> with = {}; // path: driver
};
} // namespace

KTEST_CASE(drivertable, tree)
{
	const std::map<uint64_t, uint32_t> slots = {
	    {0x1000'8000, 2}, {0x1000'7000, 1}, {0x1000'1000, 4}, {0x1000'2000, 16}};
	const std::map<std::string, std::string> virt = {{"/soc/serial@10000000", "uart16550"},
	                                                 {"/soc/rtc@101000", "goldfish_rtc"},
	                                                 {"/soc/virtio_mmio@10008000", "virtio_block"},
	                                                 {"/soc/virtio_mmio@10007000", "virtio_net"},
	                                                 {"/soc/virtio_mmio@10001000", "virtio_rng"}};
	const Machine machines[] = {
	    {"qemu-virt-plic-4", slots, virt},
	    {"qemu-virt-aia-4", slots, virt},
	    {"k1-orangepi-rv2", {}, {{"/soc/dma-bus/serial@d4017000", "uart16550"}}}};
	const std::string table = slurp(KAOS_TABLE);
	for (const Machine& m : machines) {
		const std::string tree =
		    slurp(std::string(KAOS_SOURCE "/tests/data/dtb/") + m.tree + ".dtb");
		Devices d({tree.begin(), tree.end()}, "driver none\nimage n\nmatch compatible none\n",
		          m.virtio);
		std::memcpy(d.table.data(), table.data(), std::min(table.size(), d.table.size() * 8));
		REQUIRE(kaos::drivertable::DriverTable::open(
		            std::as_bytes(std::span(d.table)).first(table.size()), d.drivers) == nullptr);
		REQUIRE(d.build() == GraphError::Ok);
		std::map<std::string, std::string> found;
		for (uint32_t i = 0; i < d.graph.parts(); i++) {
			for (const auto& x : d.graph.part(i).instances) {
				found[d.path(x.tree_offset)] = d.name(i);
			}
		}
		for (const auto& [path, driver] : m.with) {
			if (found[path] != driver) {
				std::printf("FAIL %s: %s has '%s', not %s\n", m.tree, path.c_str(),
				            found[path].c_str(), driver.c_str());
			}
			CHECK(found[path] == driver);
		}
		for (const auto& [path, driver] : found) {
			if (!m.with.contains(path) && !driver.empty()) {
				std::printf("FAIL %s: %s has %s, which is not in the list\n", m.tree, path.c_str(),
				            driver.c_str());
				CHECK(false);
			}
		}
	}
}
