// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `graph.fuzz` (LLD-05.1 §8): any blob, with the drivers of P2. What comes out holds together.
#include "graph_rig.hpp"

using namespace kaos::test;

namespace {

void need(bool ok)
{
	if (!ok) {
		std::abort();
	}
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	static Devices d(
	    [] {
		    const std::string s = slurp(KAOS_SOURCE "/tests/data/dtb/k1-orangepi-rv2.dtb");
		    return std::vector<uint8_t>(s.begin(), s.end());
	    }(),
	    slurp(KAOS_SOURCE "/tests/host/devices/drivers.txt"));
	d.virtio = {{0x1000'1000, 2}};
	d.tree.assign(data, data + size);
	if (kaos::fdt::Blob::open(d.tree, d.blob) != kaos::fdt::Error::Ok ||
	    d.blob.validate() != kaos::fdt::Error::Ok || d.build() != GraphError::Ok) {
		return 0;
	}
	const Graph& g = d.graph;
	std::vector<uint64_t> out(8192);
	for (uint32_t i = 0; i < g.parts(); i++) {
		const Part& p = g.part(i);
		need(!p.instances.empty() && p.instances.size() <= kPartNodesMax &&
		     p.feeds.size() <= kFeedsMax);
		for (const uint32_t from : p.providers) {
			need(from == kNone || (from < g.parts() && from != i));
		}
		for (const auto& x : p.inputs) {
			need(x.feed < p.feeds.size() && x.cell_count <= 3);
			need(p.providers[x.feed] == kNone ||
			     x.instance < g.part(p.providers[x.feed]).instances.size());
		}
		need(p.state == State::Waiting || p.why != 0);
		need(g.block(i, 1, std::as_writable_bytes(std::span(out))) != 0);
	}
	uint32_t waiting = 0;
	for (uint32_t i = g.next_ready(kNone), n = 0; i != kNone && n < 64;
	     i = g.next_ready(kNone), n++) {
		d.graph.set(i, State::Running);
	}
	for (uint32_t i = 0; i < g.parts() && g.parts() <= 64; i++) {
		waiting += g.part(i).state == State::Waiting ? 1 : 0;
	}
	need(waiting == 0); // each runs, or is known never to
	(void)d.picture();
	return 0;
}
