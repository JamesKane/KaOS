// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "facts_dump.hpp"

#include <cstdio>

namespace kaos::test {

using namespace kaos::boot;

namespace {

template <typename... A> void line(std::string& s, const char* fmt, A... a)
{
	char buf[512];
	std::snprintf(buf, sizeof buf, fmt, a...);
	s += buf;
	s += '\n';
}

const char* intc_name(IntcKind k)
{
	return k == IntcKind::Plic ? "Plic" : k == IntcKind::AiaMsi ? "AiaMsi" : "None";
}

using ull = unsigned long long;

} // namespace

std::string ext_list(ExtSet s)
{
	std::string out;
	for (u32 e = 0; e < EXT_COUNT; ++e) {
		if (s.has(Ext(e))) {
			if (!out.empty()) {
				out += ',';
			}
			out += ext_name(Ext(e));
		}
	}
	return out.empty() ? "-" : out;
}

std::string dump_facts(const BootFacts& f, ParseResult r)
{
	std::string s;
	if (r.error == Error::DtbInvalid) {
		line(s, "result %s %s", error_name(r.error), fdt::error_name(fdt::Error(r.detail)));
	} else if (r.error == Error::BootHartUnusable) {
		line(s, "result %s %s", error_name(r.error), hart_reject_name(HartReject(r.detail)));
	} else {
		line(s, "result %s", error_name(r.error));
	}
	line(s, "boot_hart %llu", ull(f.boot_hart));
	line(s, "dtb_size %llu", ull(f.dtb_size));
	line(s, "timebase_hz %llu", ull(f.timebase_hz));
	for (u32 i = 0; i < f.ram_count; ++i) {
		line(s, "ram %#llx %#llx", ull(f.ram[i].base), ull(f.ram[i].size));
	}
	line(s, "ram_dropped %#llx", ull(f.ram_dropped_bytes));
	for (u32 i = 0; i < f.reserved_count; ++i) {
		line(s, "reserved %#llx %#llx%s%s", ull(f.reserved[i].base), ull(f.reserved[i].size),
		     f.reserved[i].flags & MEM_NO_MAP ? " no-map" : "",
		     f.reserved[i].flags & MEM_MEMRESERVE ? " memreserve" : "");
	}
	line(s, "reserved_ignored %u", f.reserved_ignored);
	line(s, "panic_record %#llx", ull(f.panic_record_pa));
	for (u32 i = 0; i < f.owned_count; ++i) {
		line(s, "owned %#llx %#llx", ull(f.owned[i].base), ull(f.owned[i].size));
	}
	for (u32 i = 0; i < f.fw_range_count; ++i) {
		line(s, "firmware %#llx %#llx", ull(f.fw_ranges[i].base), ull(f.fw_ranges[i].size));
	}
	line(s, "srst_broken %u", unsigned(f.srst_broken));
	line(s, "initrd %#llx %#llx%s", ull(f.initrd.base), ull(f.initrd.size),
	     f.initrd_rejected ? " rejected" : "");
	line(s, "cmdline \"%.*s\"%s", int(f.cmdline_len), f.cmdline,
	     f.cmdline_truncated ? " truncated" : "");
	line(s, "rng_seed_len %u", f.rng_seed_len);
	line(s,
	     "opt console=%u vm=%u maxcpus=%u intc=%u cbom=%u watchdog=%u panic_reset=%u isa_add=%s "
	     "isa_unknown=%u",
	     unsigned(f.opt.console), unsigned(f.opt.vm), f.opt.maxcpus, unsigned(f.opt.intc),
	     unsigned(f.opt.cbom), f.opt.watchdog_s, unsigned(f.opt.panic_reset),
	     ext_list(f.opt.isa_add).c_str(), f.opt.isa_unknown);
	line(s, "harts %u over_limit %u duplicates %u boot_index %u cores %u", f.hart_count,
	     f.harts_over_limit, f.duplicate_harts, f.boot_index, f.cores);
	for (u32 i = 0; i < f.hart_count; ++i) {
		const HartFacts& h = f.harts[i];
		line(s,
		     "hart %llu status=%u mmu=%u usable=%u reason=%s core=%d cbo=%u/%u/%u intc_ph=%#x "
		     "plic_s=%d imsic=%#llx",
		     ull(h.hartid), h.status, h.mmu, h.usable, hart_reject_name(h.reason), int(h.core),
		     h.cbom, h.cboz, h.cbop, h.intc_phandle, int(h.plic_s_context), ull(h.imsic_s_file_pa));
		line(s, "  ext_dt %s", ext_list(h.ext_dt).c_str());
		if (!(h.ext == h.ext_dt)) {
			line(s, "  ext %s", ext_list(h.ext).c_str());
		}
	}
	line(s, "unknown_ext_names %u bad_block_sizes %u ignored_props %u", f.unknown_ext_names,
	     f.bad_block_sizes, f.ignored_props);
	const IntcFacts& in = f.intc;
	line(s, "intc %s rejected=%#x plic_present=%u aia_present=%u", intc_name(in.kind), in.rejected,
	     unsigned(in.plic_present), unsigned(in.aia_present));
	if (in.plic_present) {
		line(s, "plic %#llx %#llx ndev=%u", ull(in.plic_base), ull(in.plic_size), in.plic_ndev);
	}
	if (in.aia_present) {
		line(s, "aplic %#llx %#llx sources=%u", ull(in.aplic_base), ull(in.aplic_size),
		     in.aplic_sources);
		for (u32 g = 0; g < in.imsic_groups; ++g) {
			line(s, "imsic %#llx %#llx", ull(in.imsic_base[g]), ull(in.imsic_size[g]));
		}
		line(s, "imsic ids=%u guest=%u hart=%u group=%u shift=%u", in.imsic_ids, in.guest_bits,
		     in.hart_bits, in.group_bits, in.group_shift);
	}
	const ConsoleFacts& c = f.console;
	line(s, "console %s %#llx %#llx shift=%u width=%u clock=%u baud=%u irq=%u",
	     c.kind == ConsoleKind::Ns16550 ? "ns16550" : "none", ull(c.base), ull(c.size), c.reg_shift,
	     c.io_width, c.clock_hz, c.baud, c.irq);
	std::string irqs;
	for (u32 i = 0; i < f.n_irq_specs; ++i) {
		char b[32];
		std::snprintf(b, sizeof b, " %u:%u", f.irq_specs[i].source, f.irq_specs[i].dt_type);
		irqs += b;
	}
	line(s, "irq_specs %u dropped=%u conflicts=%u%s", f.n_irq_specs, f.irq_specs_dropped,
	     f.irq_type_conflicts, irqs.c_str());
	line(s, "has_pcie %u", unsigned(f.has_pcie));
	line(s, "device_nodes %u", f.device_nodes);
	return s;
}

} // namespace kaos::test
