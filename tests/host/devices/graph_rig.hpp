// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A graph over a blob and a table in text, and its picture in text.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <kaos/devicegraph/graph.hpp>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace kaos::test {

using namespace kaos::devices;

inline std::string slurp(const std::string& path)
{
	std::ifstream f(path, std::ios::binary);
	return {std::istreambuf_iterator<char>(f), {}};
}

struct Devices {
	std::vector<uint8_t> tree;
	std::map<uint64_t, uint32_t> virtio; // what is behind a page
	std::vector<uint64_t> table = std::vector<uint64_t>(KAOS_DRIVERS_SIZE_MAX / 8), memory;
	fdt::Blob blob;
	drivertable::DriverTable drivers;
	Graph graph;

	explicit Devices(std::vector<uint8_t> t, const std::string& manifests,
	                 std::map<uint64_t, uint32_t> slots = {})
	    : tree(std::move(t)), virtio(std::move(slots))
	{
		const auto b = std::make_unique<drivertable::Builder>();
		drivertable::Error e;
		if (!drivertable::parse({manifests.data(), manifests.size()}, "m", *b, e)) {
			std::fprintf(stderr, "line %u: %s\n", e.line, e.text);
			std::abort();
		}
		const uint32_t n = b->finish(std::as_writable_bytes(std::span(table)), e);
		if (n == 0 ||
		    drivertable::DriverTable::open(std::as_bytes(std::span(table)).first(n), drivers) !=
		        nullptr ||
		    fdt::Blob::open(tree, blob) != fdt::Error::Ok || blob.validate() != fdt::Error::Ok) {
			std::abort();
		}
		if (build() != GraphError::Ok) {
			std::abort();
		}
	}
	GraphError build()
	{
		memory.assign(Graph::space(blob) / 8 + 1, 0);
		return graph.build(blob, drivers,
		                   {.look =
		                        [](void* me, uint64_t page) {
			                        const auto& v = static_cast<Devices*>(me)->virtio;
			                        const auto at = v.find(page);
			                        return at != v.end() ? at->second : 0;
		                        },
		                    .context = this},
		                   std::as_writable_bytes(std::span(memory)));
	}

	std::string path(uint32_t at) const
	{
		service::TextOf<200> t;
		graph.path(at, t);
		return {t.data(), t.size()};
	}
	std::string name(uint32_t part) const
	{
		const kstd::StrView n = drivers.name(graph.part(part).driver);
		return {n.data(), n.size()};
	}
	// The part of a driver that has the node at `path`.
	uint32_t at(const std::string& path_of) const
	{
		for (uint32_t i = 0; i < graph.parts(); i++) {
			for (const auto& x : graph.part(i).instances) {
				if (path(x.tree_offset) == path_of) {
					return i;
				}
			}
		}
		return kNone;
	}
	static std::string hex(uint64_t v)
	{
		char s[20];
		std::snprintf(s, sizeof s, "%llx", static_cast<unsigned long long>(v));
		return s;
	}
	std::string picture() const
	{
		static const char* const kStates[] = {"waiting",  "no driver", "disabled", "stuck",
		                                      "feeding",  "starting",  "adopting", "running",
		                                      "cleaning", "stopping",  "failed"};
		static const char* const kKinds[] = {"?",     "regulator", "domain", "pins", "clock",
		                                     "reset", "gpio",      "field",  "i2c",  "nvmem"};
		std::string s;
		for (uint32_t i = 0; i < graph.parts(); i++) {
			const Part& p = graph.part(i);
			s += std::to_string(i) + " " + name(i) + ": " + kStates[uint32_t(p.state)];
			if (p.why != 0) {
				s += std::string(", ") + why_text(p.why);
			}
			if (p.culprit != kNone) {
				s += ", " + path(p.culprit);
			}
			s += '\n';
			for (const auto& x : p.instances) {
				s += "\t" + path(x.tree_offset) + " n " + std::to_string(x.number) + " match " +
				     std::to_string(x.match);
				for (uint32_t k = 0; k < x.ranges; k++) {
					const auto& r = p.ranges[x.first_range + k];
					s += " reg " + hex(r.base) + "+" + hex(r.size);
				}
				for (uint32_t k = 0; k < x.lines; k++) {
					const auto& l = p.lines[x.first_line + k];
					s += " line " + std::to_string(l.source) + "/" + std::to_string(l.flags);
				}
				if (x.stream != KAOS_DEVICE_NO_STREAM) {
					s += " stream " + hex(p.streams[x.stream].id) + "/" +
					     std::to_string(p.streams[x.stream].flags);
				}
				s += '\n';
			}
			s += "\tpart";
			for (const kaos_range& m : p.spec.mmio) {
				s += m.pages != 0 ? " " + hex(m.base) + "+" + std::to_string(m.pages) : "";
			}
			for (const kaos_wire& w : p.spec.wires) {
				s += w.count != 0
				         ? " wires " + std::to_string(w.first) + "+" + std::to_string(w.count)
						 : "";
			}
			s += '\n';
			for (const kaos_dma_id& d : p.spec.dma) {
				for (uint32_t k = 0; d.count != 0 && k < d.nwin; k++) {
					s += "\treach " + hex(d.win[k].phys_lo) + "-" + hex(d.win[k].phys_hi) +
					     " bus -" + hex(d.win[k].bus_offset) + "\n";
				}
			}
			for (uint32_t f = 0; f < p.feeds.size(); f++) {
				s += "\tfeed " + std::to_string(p.first_feed + f) + " from " +
				     (p.providers[f] == kNone ? "nobody" : std::to_string(p.providers[f])) + " " +
				     path(p.feeds[f].provider) + "\n";
				for (uint32_t k = 0; k < p.feeds[f].inputs; k++) {
					const auto& x = p.inputs[p.feeds[f].first_input + k];
					kstd::StrView prop;
					(void)blob.name_at(x.property, prop);
					s += "\t\t" + std::to_string(x.item) + " " + kKinds[x.kind] + " " +
					     std::to_string(x.instance);
					for (uint32_t c = 0; c < x.cell_count; c++) {
						const bool node = c == 0 && (x.kind == 1 || x.kind == 3 || x.kind == 9);
						s += " " + (node ? path(x.cells[c]) : hex(x.cells[c]));
					}
					s += " (" + std::string(prop.data(), prop.size()) + " " +
					     std::to_string(x.index) + ")\n";
				}
			}
		}
		return s;
	}
};

} // namespace kaos::test
