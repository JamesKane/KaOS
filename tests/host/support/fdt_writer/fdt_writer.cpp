// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "fdt_writer.hpp"

#include "../fdt_builder.hpp"

#include <cstdio>
#include <string>

namespace kaos::test {

using namespace kaos::crucible::host;

namespace {
std::string hex(std::uint64_t v)
{
	char s[24];
	std::snprintf(s, sizeof s, "%llx", (unsigned long long)v);
	return s;
}
std::uint32_t hi(std::uint64_t v)
{
	return std::uint32_t(v >> 32);
}
std::uint32_t lo(std::uint64_t v)
{
	return std::uint32_t(v);
}
} // namespace

std::vector<std::uint8_t> write_fdt(const Config& c)
{
	// Phandles: cpu-intc of core i is 1 + i; the PLIC, IMSIC and APLIC follow.
	const std::uint32_t ph_plic = 0x100, ph_imsic = 0x101, ph_aplic = 0x102;
	FdtBuilder b;
	b.begin("")
	    .u32s("#address-cells", {2})
	    .u32s("#size-cells", {2})
	    .str("compatible", {"kaos,crucible-host"});
	b.begin("chosen").str("stdout-path", {"/soc/serial@" + hex(c.uart)}).end();

	b.begin("cpus")
	    .u32s("#address-cells", {1})
	    .u32s("#size-cells", {0})
	    .u32s("timebase-frequency", {std::uint32_t(c.timebase_hz)});
	std::initializer_list<std::string> base = {"i",     "m",        "a",   "f",   "d",     "c",
	                                           "zicsr", "zifencei", "zba", "zbb", "zicntr"};
	for (std::uint32_t i = 0; i < c.cores; i++) {
		std::vector<std::uint8_t> exts;
		auto add = [&](const std::string& s) {
			exts.insert(exts.end(), s.begin(), s.end());
			exts.push_back(0);
		};
		for (const std::string& s : base) {
			add(s);
		}
		if (c.has(Feature::zicbom)) {
			add("zicbom");
		}
		if (c.has(Feature::zicboz)) {
			add("zicboz");
		}
		if (c.has(Feature::svpbmt)) {
			add("svpbmt");
		}
		if (c.has(Feature::sstc)) {
			add("sstc");
		}
		if (c.has(Feature::v)) {
			add("v");
		}
		if (c.intc == Intc::aia) {
			add("ssaia");
		}
		b.begin("cpu@" + hex(c.hartid(i)))
		    .str("device_type", {"cpu"})
		    .u32s("reg", {std::uint32_t(c.hartid(i))})
		    .str("status", {"okay"})
		    .str("riscv,isa-base", {"rv64i"})
		    .prop("riscv,isa-extensions", exts)
		    .str("mmu-type", {c.paging == Paging::sv48 ? "riscv,sv48" : "riscv,sv39"});
		if (c.has(Feature::zicbom)) {
			b.u32s("riscv,cbom-block-size", {c.cbom_block});
		}
		if (c.has(Feature::zicboz)) {
			b.u32s("riscv,cboz-block-size", {c.cbom_block});
		}
		b.begin("interrupt-controller")
		    .str("compatible", {"riscv,cpu-intc"})
		    .u32s("#interrupt-cells", {1})
		    .empty("interrupt-controller")
		    .u32s("phandle", {1 + i})
		    .end();
		b.end();
	}
	b.end();

	for (const Bank& m : c.ram) {
		b.begin("memory@" + hex(m.base))
		    .str("device_type", {"memory"})
		    .u32s("reg", {hi(m.base), lo(m.base), hi(m.bytes), lo(m.bytes)})
		    .end();
	}
	if (!c.reserved.empty()) {
		b.begin("reserved-memory")
		    .u32s("#address-cells", {2})
		    .u32s("#size-cells", {2})
		    .empty("ranges");
		for (const Bank& r : c.reserved) {
			b.begin("reserved@" + hex(r.base))
			    .u32s("reg", {hi(r.base), lo(r.base), hi(r.bytes), lo(r.bytes)})
			    .empty("no-map")
			    .end();
		}
		b.end();
	}

	b.begin("soc")
	    .u32s("#address-cells", {2})
	    .u32s("#size-cells", {2})
	    .str("compatible", {"simple-bus"})
	    .empty("ranges");
	std::uint32_t uart_parent;
	if (c.intc == Intc::plic) {
		std::vector<std::uint8_t> ext;
		auto cell = [&](std::uint32_t v) {
			for (unsigned k = 0, s = 24; k <= 3; ++k, s -= 8) {
				ext.push_back(std::uint8_t(v >> s));
			}
		};
		for (std::uint32_t i = 0; i < c.cores; i++) { // M-mode context, then S-mode
			cell(1 + i);
			cell(11);
			cell(1 + i);
			cell(9);
		}
		b.begin("plic@c000000")
		    .str("compatible", {"sifive,plic-1.0.0", "riscv,plic0"})
		    .u32s("reg", {0, 0xc000000, 0, 0x600000})
		    .u32s("riscv,ndev", {c.intc_sources})
		    .u32s("#interrupt-cells", {1})
		    .empty("interrupt-controller")
		    .prop("interrupts-extended", ext)
		    .u32s("phandle", {ph_plic})
		    .end();
		uart_parent = ph_plic;
	} else {
		std::vector<std::uint8_t> ext;
		for (std::uint32_t i = 0; i < c.cores; i++) {
			for (std::uint32_t v : {1 + i, 9u}) {
				for (unsigned k = 0, s = 24; k <= 3; ++k, s -= 8) {
					ext.push_back(std::uint8_t(v >> s));
				}
			}
		}
		b.begin("imsics@28000000")
		    .str("compatible", {"riscv,imsics"})
		    .u32s("reg", {0, 0x28000000, 0, 0x1000 * c.cores})
		    .prop("interrupts-extended", ext)
		    .u32s("riscv,num-ids", {255})
		    .empty("interrupt-controller")
		    .empty("msi-controller")
		    .u32s("#interrupt-cells", {0})
		    .u32s("phandle", {ph_imsic})
		    .end();
		b.begin("aplic@d000000")
		    .str("compatible", {"riscv,aplic"})
		    .u32s("reg", {0, 0xd000000, 0, 0x8000})
		    .u32s("riscv,num-sources", {c.intc_sources})
		    .u32s("msi-parent", {ph_imsic})
		    .u32s("#interrupt-cells", {2})
		    .empty("interrupt-controller")
		    .u32s("phandle", {ph_aplic})
		    .end();
		uart_parent = ph_aplic;
	}
	b.begin("serial@" + hex(c.uart))
	    .str("compatible", {"ns16550a"})
	    .u32s("reg", {hi(c.uart), lo(c.uart), 0, 0x100})
	    .u32s("reg-shift", {c.uart_reg_shift})
	    .u32s("clock-frequency", {3686400})
	    .u32s("interrupt-parent", {uart_parent});
	if (c.intc == Intc::plic) {
		b.u32s("interrupts", {10});
	} else {
		b.u32s("interrupts", {10, 4});
	}
	b.end();
	b.end();
	b.end();
	return b.finish();
}

} // namespace kaos::test
