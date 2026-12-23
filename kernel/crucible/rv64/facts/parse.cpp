// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// boot::parse (LLD-01.6 §4.3–§4.8, §4.11, §4.12): the devicetree, read once, into BootFacts.
// The blob is validated whole first (fdt::Blob::validate), so the queries after it fail only
// with NotFound, which every read here treats as "absent".
#include "facts.hpp"
#include "report.hpp"

namespace kaos::boot {

using fdt::Blob;
using fdt::Prop;
using kstd::StrView;

namespace {

constexpr u64 PAGE = 4096;
constexpr u32 EID_SRST = 0x53525354;
constexpr u32 NONE = ~0u;
constexpr u32 RAW_RAM_MAX = 128;               // reg pairs collected before merging
constexpr u32 MAX_INTERRUPT_CONTROLLERS = 128; // the trees seen have at most 20

bool get(const Blob& b, u32 node, StrView name, Prop& p)
{
	return b.prop(node, name, p) == fdt::Error::Ok;
}

bool get_str(const Blob& b, u32 node, StrView name, StrView& s)
{
	Prop p;
	return get(b, node, name, p) && fdt::as_string(p, s);
}

bool get_u32(const Blob& b, u32 node, StrView name, u32& v)
{
	Prop p;
	return get(b, node, name, p) && fdt::read_u32(p, v);
}

// Iterates the children of `node`; stops on NotFound (and on any error, which validate()
// has ruled out).
template <typename Fn> void children(const Blob& b, u32 node, Fn&& fn)
{
	u32 c;
	for (fdt::Error e = b.first_child(node, c); e == fdt::Error::Ok; e = b.next_sibling(c, c)) {
		fn(c);
	}
}

// `reg`-style (address, size) pairs of `p` with the given cells. False (and nothing read) if
// the length is not a whole number of pairs.
template <typename Fn> bool reg_pairs(Prop p, u32 ac, u32 sc, Fn&& fn)
{
	const u32 per = (ac + sc) * 4;
	if (ac == 0 || ac > 2 || sc > 2 || per == 0 || p.len % per != 0) {
		return false;
	}
	for (u32 i = 0; i < p.len / per; ++i) {
		u64 base = 0, size = 0;
		fdt::cells(p, i * (ac + sc), ac, base);
		if (sc != 0) {
			fdt::cells(p, i * (ac + sc) + ac, sc, size);
		}
		fn(base, size);
	}
	return true;
}

struct Ctx {
	const Blob& b;
	BootFacts& f;
	Report* r;
	u32 root_ac, root_sc;
	bool isa_ok[MAX_HARTS];

	void ignored(u32 node)
	{
		++f.ignored_props;
		if (r) {
			r->add(ReportKind::PropIgnored, Severity::Degraded, 0, node, 1, "malformed property");
		}
	}
};

u64 round_up(u64 v, u64 a)
{
	return v > ~u64(0) - (a - 1) ? ~u64(0) & ~(a - 1) : (v + a - 1) & ~(a - 1);
}
u64 round_down(u64 v, u64 a)
{
	return v & ~(a - 1);
}

void drop_ram(Ctx& c, u64 base, u64 size)
{
	c.f.ram_dropped_bytes += size;
	if (c.r) {
		c.r->add(ReportKind::RamDropped, Severity::Degraded, 0, base, size, "RAM %llx+%llx dropped",
		         static_cast<unsigned long long>(base), static_cast<unsigned long long>(size));
	}
}

// ---- §4.6 RAM ----------------------------------------------------------------------------

void read_ram(Ctx& c)
{
	MemRange raw[RAW_RAM_MAX];
	u32 n = 0, overflow = 0;
	children(c.b, Blob::ROOT, [&](u32 node) {
		if (!c.b.prop_is(node, "device_type", "memory") || !c.b.okay(node)) {
			return;
		}
		Prop reg;
		if (!get(c.b, node, "reg", reg)) {
			return;
		}
		if (!reg_pairs(reg, c.root_ac, c.root_sc, [&](u64 base, u64 size) {
			    if (size == 0) {
				    return;
			    }
			    if (base + size < base) {
				    size = ~u64(0) - base; // clamp a range that wraps
			    }
			    if (n < RAW_RAM_MAX) {
				    raw[n++] = {base, size, 0, 0};
			    } else {
				    ++overflow;
			    }
		    })) {
			c.ignored(node);
		}
	});
	(void)overflow;
	// Sort by base (insertion sort: n is small), merge overlapping or touching ranges.
	for (u32 i = 1; i < n; ++i) {
		for (u32 j = i; j > 0 && raw[j - 1].base > raw[j].base; --j) {
			const MemRange t = raw[j];
			raw[j] = raw[j - 1];
			raw[j - 1] = t;
		}
	}
	u32 m = 0;
	for (u32 i = 0; i < n; ++i) {
		const u64 end = raw[i].base + raw[i].size;
		if (m > 0 && raw[i].base <= raw[m - 1].base + raw[m - 1].size) {
			const u64 prev_end = raw[m - 1].base + raw[m - 1].size;
			if (end > prev_end) {
				raw[m - 1].size = end - raw[m - 1].base;
			}
		} else {
			raw[m++] = raw[i];
		}
	}
	// Round inward to 4 KiB; keep up to MAX_RAM_RANGES.
	for (u32 i = 0; i < m; ++i) {
		const u64 base = round_up(raw[i].base, PAGE);
		const u64 end = round_down(raw[i].base + raw[i].size, PAGE);
		if (end <= base) {
			continue;
		}
		if (c.f.ram_count < MAX_RAM_RANGES) {
			c.f.ram[c.f.ram_count++] = {base, end - base, 0, 0};
		} else {
			drop_ram(c, base, end - base);
		}
	}
}

// ---- §4.3 reservations -------------------------------------------------------------------

bool add_reserved(Ctx& c, u64 base, u64 size, u32 flags)
{
	if (size == 0) {
		return true;
	}
	if (c.f.reserved_count >= MAX_RESERVED) {
		return false;
	}
	if (base + size < base) {
		size = ~u64(0) - base;
	}
	c.f.reserved[c.f.reserved_count++] = {base, size, flags, 0};
	return true;
}

bool read_reserved(Ctx& c)
{
	u64 a, s;
	for (u32 i = 0; c.b.memreserve_entry(i, a, s); ++i) {
		if (!add_reserved(c, a, s, MEM_MEMRESERVE)) {
			return false;
		}
	}
	u32 rm;
	if (c.b.by_path("/reserved-memory", rm) != fdt::Error::Ok) {
		return true;
	}
	u32 ac, sc;
	c.b.own_cells(rm, ac, sc);
	bool ok = true;
	children(c.b, rm, [&](u32 node) {
		if (!ok || !c.b.okay(node)) {
			return;
		}
		Prop reg;
		if (!get(c.b, node, "reg", reg)) {
			// A dynamic reservation (size and alignment only): firmware placed nothing yet.
			++c.f.reserved_ignored;
			if (c.r) {
				c.r->add(ReportKind::ReservedIgnored, Severity::Info, 0, node, 0,
				         "dynamic reservation");
			}
			return;
		}
		Prop nomap;
		const u32 flags = get(c.b, node, "no-map", nomap) ? MEM_NO_MAP : 0;
		const bool panic_rec = c.b.compatible(node, "kaos,panic-record");
		if (!reg_pairs(reg, ac, sc, [&](u64 base, u64 size) {
			    if (panic_rec && c.f.panic_record_pa == 0) {
				    c.f.panic_record_pa = base;
			    }
			    ok = ok && add_reserved(c, base, size, flags);
		    })) {
			c.ignored(node);
		}
	});
	return ok;
}

// ---- §4.3 /chosen ------------------------------------------------------------------------

void read_chosen(Ctx& c, u32 chosen)
{
	StrView args;
	if (get_str(c.b, chosen, "bootargs", args)) {
		u32 n = u32(args.size());
		if (n > CMDLINE_MAX - 1) {
			n = CMDLINE_MAX - 1;
			c.f.cmdline_truncated = true;
		}
		for (u32 i = 0; i < n; ++i) {
			c.f.cmdline[i] = args[i];
		}
		c.f.cmdline[n] = 0;
		c.f.cmdline_len = n;
	}
	Prop p;
	if (get(c.b, chosen, "rng-seed", p)) {
		const u32 n = p.len < RNG_SEED_MAX ? p.len : RNG_SEED_MAX;
		for (u32 i = 0; i < n; ++i) {
			c.f.rng_seed[i] = p.data[i];
		}
		c.f.rng_seed_len = n;
	}
	Prop ps, pe;
	const bool has_s = get(c.b, chosen, "linux,initrd-start", ps);
	const bool has_e = get(c.b, chosen, "linux,initrd-end", pe);
	if (has_s || has_e) {
		u64 s = 0, e = 0;
		bool ok =
		    has_s && has_e && fdt::read_u32_or_u64(ps, s) && fdt::read_u32_or_u64(pe, e) && s < e;
		if (ok) {
			ok = false;
			for (u32 i = 0; i < c.f.ram_count; ++i) {
				if (s >= c.f.ram[i].base && e <= c.f.ram[i].base + c.f.ram[i].size) {
					ok = true;
				}
			}
		}
		if (ok) {
			c.f.initrd = {s, e - s, 0, 0};
		} else {
			c.f.initrd_rejected = true;
		}
	}
}

// ---- §4.4 harts --------------------------------------------------------------------------

void read_hart(Ctx& c, u32 node, u32 cpus_ac, HartFacts& h, bool& isa_ok)
{
	h = {};
	h.node = node;
	h.core = NONE;
	h.plic_s_context = NONE;
	Prop reg;
	u64 id = ~u64(0);
	if (get(c.b, node, "reg", reg) && (cpus_ac == 1 || cpus_ac == 2) && reg.len >= cpus_ac * 4) {
		fdt::cells(reg, 0, cpus_ac, id);
	} else {
		c.ignored(node);
	}
	h.hartid = id;

	StrView s;
	if (get_str(c.b, node, "status", s)) {
		h.status = (s == "okay" || s == "ok") ? 0 : s == "disabled" ? 1 : 2;
	}
	if (get_str(c.b, node, "mmu-type", s)) {
		h.mmu = s == "riscv,sv39" ? 39 : s == "riscv,sv48" ? 48 : s == "riscv,sv57" ? 57 : 0;
	}

	Prop exts;
	isa_ok = true;
	if (get(c.b, node, "riscv,isa-extensions", exts)) {
		StrView name;
		for (u32 off = 0; fdt::next_string(exts, off, name);) {
			if (!ext_add_name(name, h.ext_dt)) {
				++c.f.unknown_ext_names;
			}
		}
		if (get_str(c.b, node, "riscv,isa-base", s) && !s.starts_with("rv64")) {
			isa_ok = false;
		}
		if (h.ext_dt.has(Ext::zaamo) && h.ext_dt.has(Ext::zalrsc)) {
			h.ext_dt.add(Ext::a);
		}
	} else if (get_str(c.b, node, "riscv,isa", s)) {
		isa_ok = parse_isa(s, h.ext_dt, c.f.unknown_ext_names);
	} else {
		isa_ok = false;
	}
	h.ext = h.ext_dt | c.f.opt.isa_add;

	auto block = [&](StrView name) -> u16 {
		u32 v;
		if (!get_u32(c.b, node, name, v)) {
			return 0;
		}
		if (v < 16 || v > 4096 || (v & (v - 1)) != 0) {
			++c.f.bad_block_sizes;
			return 0;
		}
		return u16(v);
	};
	h.cbom = block("riscv,cbom-block-size");
	h.cboz = block("riscv,cboz-block-size");
	h.cbop = block("riscv,cbop-block-size");
	if (h.cbom == 0) {
		h.cbom = c.f.opt.cbom;
	}

	children(c.b, node, [&](u32 child) {
		if (h.intc_phandle == 0 && c.b.compatible(child, "riscv,cpu-intc")) {
			h.intc_phandle = c.b.phandle(child);
		}
	});
}

HartReject first_checks(const HartFacts& h, bool isa_ok)
{
	if (h.status != 0) {
		return HartReject::Disabled;
	}
	if (!isa_ok) {
		return HartReject::IsaUnparsable;
	}
	if (!h.ext.contains(FLOOR)) {
		return HartReject::BelowFloor;
	}
	if (h.mmu < 39) {
		return HartReject::NoSv39;
	}
	return HartReject::None;
}

ParseResult read_harts(Ctx& c, u32 cpus)
{
	u32 ac, sc;
	c.b.own_cells(cpus, ac, sc);
	(void)sc;
	BootFacts& f = c.f;
	children(c.b, cpus, [&](u32 node) {
		if (!c.b.prop_is(node, "device_type", "cpu")) {
			return;
		}
		if (f.hart_count >= MAX_HARTS) {
			++f.harts_over_limit;
			return;
		}
		HartFacts& h = f.harts[f.hart_count];
		read_hart(c, node, ac, h, c.isa_ok[f.hart_count]);
		for (u32 j = 0; j < f.hart_count; ++j) {
			if (f.harts[j].hartid == h.hartid && h.status == 0) {
				h.status = 1; // §6: a duplicate id is rejected Disabled
				++f.duplicate_harts;
			}
		}
		++f.hart_count;
	});

	u32 bi = NONE;
	for (u32 i = 0; i < f.hart_count; ++i) {
		if (f.harts[i].hartid == f.boot_hart && bi == NONE) {
			bi = i;
		}
	}
	if (bi == NONE) {
		return {Error::BootHartNotInDt, 0};
	}
	f.boot_index = bi;
	HartFacts& boot = f.harts[bi];
	if (HartReject r = first_checks(boot, c.isa_ok[bi]); r != HartReject::None) {
		boot.reason = r;
		return {Error::BootHartUnusable, u8(r)};
	}
	boot.usable = 1;
	boot.core = 0;
	f.cores = 1;
	const u32 max = f.opt.maxcpus != 0 && f.opt.maxcpus < MAX_CORES ? f.opt.maxcpus : MAX_CORES;
	for (u32 i = 0; i < f.hart_count; ++i) {
		if (i == bi) {
			continue;
		}
		HartFacts& h = f.harts[i];
		HartReject r = first_checks(h, c.isa_ok[i]);
		if (r == HartReject::None &&
		    (!((h.ext & CLASS) == (boot.ext & CLASS)) || h.cbom != boot.cbom ||
		     h.cboz != boot.cboz || h.cbop != boot.cbop)) {
			r = HartReject::ClassMismatch;
		}
		if (r == HartReject::None && f.cores >= max) {
			r = HartReject::OverLimit;
		}
		h.reason = r;
		if (r == HartReject::None) {
			h.usable = 1;
			h.core = f.cores++;
		}
	}
	return {Error::Ok, 0};
}

// ---- §4.12 interrupt controllers ---------------------------------------------------------

HartFacts* hart_by_intc(BootFacts& f, u32 phandle)
{
	for (u32 i = 0; i < f.hart_count; ++i) {
		if (f.harts[i].intc_phandle == phandle && phandle != 0) {
			return &f.harts[i];
		}
	}
	return nullptr;
}

bool all_usable(const BootFacts& f, bool (*has)(const HartFacts&))
{
	for (u32 i = 0; i < f.hart_count; ++i) {
		if (f.harts[i].usable && !has(f.harts[i])) {
			return false;
		}
	}
	return true;
}

u8 ceil_log2(u32 n)
{
	u8 b = 0;
	while ((u64(1) << b) < n) {
		++b;
	}
	return b;
}

constexpr StrView PLIC_COMPAT[] = {"riscv,plic0", "sifive,plic-1.0.0", "spacemit,k1-plic"};

void read_plic(Ctx& c, u32 node, u32 ac, u32 sc)
{
	IntcFacts& in = c.f.intc;
	in.plic_present = true;
	in.plic_node = node;
	in.plic_phandle = c.b.phandle(node);
	Prop reg;
	if (get(c.b, node, "reg", reg)) {
		reg_pairs(reg, ac, sc, [&](u64 base, u64 size) {
			if (in.plic_size == 0) {
				in.plic_base = base;
				in.plic_size = size;
			}
		});
	}
	get_u32(c.b, node, "riscv,ndev", in.plic_ndev);
	Prop ie;
	if (!get(c.b, node, "interrupts-extended", ie) || ie.len % 8 != 0) {
		return;
	}
	for (u32 i = 0; i < ie.len / 8; ++i) {
		const u32 ph = fdt::be32(ie.data + u64(i) * 8), irq = fdt::be32(ie.data + u64(i) * 8 + 4);
		if (ph == 0xFFFFFFFFu || irq != 9) {
			continue;
		}
		if (HartFacts* h = hart_by_intc(c.f, ph); h && h->plic_s_context == NONE) {
			h->plic_s_context = i;
		}
	}
}

// Returns true if this IMSIC node is the S-level one (every entry's irq is 9).
bool read_imsic(Ctx& c, u32 node, u32 ac, u32 sc)
{
	Prop ie;
	if (!get(c.b, node, "interrupts-extended", ie) || ie.len % 8 != 0 || ie.len == 0) {
		return false;
	}
	const u32 n = ie.len / 8;
	for (u32 i = 0; i < n; ++i) {
		if (fdt::be32(ie.data + u64(i) * 8 + 4) != 9) {
			return false;
		}
	}
	IntcFacts& in = c.f.intc;
	in.imsic_node = node;
	Prop reg;
	if (get(c.b, node, "reg", reg)) {
		reg_pairs(reg, ac, sc, [&](u64 base, u64 size) {
			if (in.imsic_groups < MAX_IMSIC_GROUPS) {
				in.imsic_base[in.imsic_groups] = base;
				in.imsic_size[in.imsic_groups] = size;
				++in.imsic_groups;
			} else {
				in.rejected |= ImsicGroupsOverLimit;
			}
		});
	}
	get_u32(c.b, node, "riscv,num-ids", in.imsic_ids);
	u32 v;
	in.guest_bits = get_u32(c.b, node, "riscv,guest-index-bits", v) && v < 8 ? u8(v) : 0;
	in.hart_bits = get_u32(c.b, node, "riscv,hart-index-bits", v) && v < 16 ? u8(v) : ceil_log2(n);
	in.group_bits = get_u32(c.b, node, "riscv,group-index-bits", v) && v < 8 ? u8(v) : 0;
	in.group_shift = get_u32(c.b, node, "riscv,group-index-shift", v) && v < 56 ? u8(v) : 24;
	if (in.imsic_groups == 0) {
		return true;
	}
	const u64 file = u64(4096) << in.guest_bits;
	for (u32 k = 0; k < n; ++k) {
		const u64 group = u64(k) >> in.hart_bits;
		const u64 idx = u64(k) & ((u64(1) << in.hart_bits) - 1);
		const u64 pa = in.imsic_base[0] + (group << in.group_shift) + idx * file;
		bool inside = false;
		for (u32 g = 0; g < in.imsic_groups; ++g) {
			if (pa >= in.imsic_base[g] && pa + file <= in.imsic_base[g] + in.imsic_size[g]) {
				inside = true;
			}
		}
		if (!inside) {
			in.rejected |= ImsicIncomplete;
			continue;
		}
		if (HartFacts* h = hart_by_intc(c.f, fdt::be32(ie.data + u64(k) * 8));
		    h && h->imsic_s_file_pa == 0) {
			h->imsic_s_file_pa = pa;
		}
	}
	return true;
}

Error read_intc(Ctx& c)
{
	u32 soc;
	if (c.b.by_path("/soc", soc) != fdt::Error::Ok) {
		soc = Blob::ROOT;
	}
	u32 ac, sc;
	c.b.own_cells(soc, ac, sc);
	IntcFacts& in = c.f.intc;
	u32 imsic_ph = 0;
	// First pass: the PLIC and the S-level IMSIC.
	children(c.b, soc, [&](u32 node) {
		if (!c.b.okay(node)) {
			return;
		}
		if (!in.plic_present && c.b.compatible(node, PLIC_COMPAT)) {
			read_plic(c, node, ac, sc);
		} else if (imsic_ph == 0 && c.b.compatible(node, "riscv,imsics") &&
		           read_imsic(c, node, ac, sc)) {
			imsic_ph = c.b.phandle(node);
		}
	});
	// Second pass: the APLIC that delivers to it.
	bool aplic_seen = false;
	children(c.b, soc, [&](u32 node) {
		if (!c.b.okay(node) || !c.b.compatible(node, "riscv,aplic")) {
			return;
		}
		aplic_seen = true;
		Prop p;
		if (get(c.b, node, "interrupts-extended", p)) {
			in.rejected |= AplicDirect; // HLD-01-D7
			return;
		}
		u32 parent;
		if (!get_u32(c.b, node, "msi-parent", parent) || imsic_ph == 0 || parent != imsic_ph) {
			return; // the M-level root, or one for another IMSIC
		}
		if (in.aplic_node != 0) {
			return;
		}
		in.aplic_node = node;
		in.aplic_phandle = c.b.phandle(node);
		Prop reg;
		if (get(c.b, node, "reg", reg)) {
			reg_pairs(reg, ac, sc, [&](u64 base, u64 size) {
				if (in.aplic_size == 0) {
					in.aplic_base = base;
					in.aplic_size = size;
				}
			});
		}
		get_u32(c.b, node, "riscv,num-sources", in.aplic_sources);
	});
	if (imsic_ph != 0 && aplic_seen && in.aplic_node == 0 && !(in.rejected & AplicDirect)) {
		in.rejected |= AplicNoMsiParent;
	}
	in.aia_present = imsic_ph != 0;

	const bool plic_ok = in.plic_present && all_usable(c.f, [](const HartFacts& h) {
		                     return h.plic_s_context != NONE;
	                     });
	if (in.plic_present && !plic_ok) {
		in.rejected |= PlicHartUnrouted;
	}
	const bool imsic_ok =
	    imsic_ph != 0 && all_usable(c.f, [](const HartFacts& h) { return h.imsic_s_file_pa != 0; });
	if (imsic_ph != 0 && !imsic_ok) {
		in.rejected |= ImsicIncomplete;
	}
	const bool aia_ok = imsic_ok && in.aplic_node != 0;

	const IntcChoice want = c.f.opt.intc;
	if (want == IntcChoice::Plic && plic_ok) {
		in.kind = IntcKind::Plic;
	} else if (want == IntcChoice::Aia && aia_ok) {
		in.kind = IntcKind::AiaMsi;
	} else {
		in.kind = aia_ok ? IntcKind::AiaMsi : plic_ok ? IntcKind::Plic : IntcKind::None;
	}
	return in.kind == IntcKind::None ? Error::NoIntc : Error::Ok;
}

// The specifiers of every okay node against the chosen controller (§4.12, last part).
void read_irq_specs(Ctx& c)
{
	BootFacts& f = c.f;
	const u32 ctrl_node = f.intc.kind == IntcKind::Plic ? f.intc.plic_node : f.intc.aplic_node;
	const u32 ctrl = f.intc.kind == IntcKind::Plic ? f.intc.plic_phandle : f.intc.aplic_phandle;
	if (ctrl == 0) {
		return;
	}
	u32 cells = 1;
	get_u32(c.b, ctrl_node, "#interrupt-cells", cells);
	if (cells == 0 || cells > 4) {
		return;
	}

	auto add = [&](u32 source, u8 type) {
		for (u32 i = 0; i < f.n_irq_specs; ++i) {
			if (f.irq_specs[i].source == source) {
				if (f.irq_specs[i].dt_type != type) {
					++f.irq_type_conflicts;
					if (c.r) {
						c.r->add(ReportKind::IrqTypeConflict, Severity::Degraded, source,
						         f.irq_specs[i].dt_type, type, "irq %u: two trigger types", source);
					}
				}
				return;
			}
		}
		if (f.n_irq_specs < MAX_IRQ_SPECS) {
			f.irq_specs[f.n_irq_specs++] = {source, type, {0, 0, 0}};
		} else {
			++f.irq_specs_dropped;
		}
	};
	auto entry = [&](const u8* p) {
		add(fdt::be32(p), cells >= 2 ? u8(fdt::be32(p + 4) & 0xFF) : 0);
	};

	// Every interrupt controller's #interrupt-cells, gathered in one walk, so an
	// interrupts-extended entry costs a table lookup, never a walk of the tree.
	struct Ctl {
		u32 ph, cells;
	};
	Ctl ctls[MAX_INTERRUPT_CONTROLLERS];
	u32 nctl = 0;
	c.b.walk([&](u32 node, u32) {
		u32 v = 0;
		const u32 ph = get_u32(c.b, node, "#interrupt-cells", v) && v <= 4 ? c.b.phandle(node) : 0;
		if (ph != 0) {
			if (nctl < MAX_INTERRUPT_CONTROLLERS) {
				ctls[nctl++] = {ph, v};
			} else {
				++f.irq_specs_dropped; // too many controllers: their specifiers are unread
			}
		}
		return true;
	});
	auto cells_of = [&](u32 ph) -> u32 {
		for (u32 i = 0; i < nctl; ++i) {
			if (ctls[i].ph == ph) {
				return ctls[i].cells;
			}
		}
		return 0;
	};

	u32 parent_at[fdt::FDT_MAX_DEPTH] = {};
	c.b.walk([&](u32 node, u32 depth) {
		if (!c.b.okay(node)) {
			return false;
		}
		u32 ip = depth > 0 ? parent_at[depth - 1] : 0;
		get_u32(c.b, node, "interrupt-parent", ip);
		parent_at[depth] = ip;
		Prop p;
		if (ip == ctrl && get(c.b, node, "interrupts", p) && p.len % (cells * 4) == 0) {
			for (u32 i = 0; i < p.len / (cells * 4); ++i) {
				entry(p.data + u64(i) * cells * 4);
			}
		}
		if (get(c.b, node, "interrupts-extended", p)) {
			u32 off = 0;
			while (off + 4 <= p.len) {
				const u32 ph = fdt::be32(p.data + off);
				const u32 n = ph == ctrl ? cells : cells_of(ph);
				if (n == 0 || off + 4 + n * 4 > p.len) {
					break;
				}
				if (ph == ctrl) {
					entry(p.data + off + 4);
				}
				off += 4 + n * 4;
			}
		}
		return true;
	});
}

// ---- §4.11 console -----------------------------------------------------------------------

constexpr StrView UART_COMPAT[] = {"ns16550a", "ns16550", "snps,dw-apb-uart", "intel,xscale-uart",
                                   "spacemit,k1-uart"};

void read_console(Ctx& c, u32 chosen)
{
	ConsoleFacts& con = c.f.console;
	con = {};
	if (c.f.opt.console == ConsoleChoice::Sbi || c.f.opt.console == ConsoleChoice::None) {
		return;
	}
	StrView sp;
	if (!get_str(c.b, chosen, "stdout-path", sp)) {
		return;
	}
	const std::size_t colon = sp.find(':');
	StrView path = sp.substr(0, colon);
	if (colon != StrView::npos) {
		u32 baud = 0;
		for (std::size_t i = colon + 1;
		     i < sp.size() && sp[i] >= '0' && sp[i] <= '9' && baud < 100000000; ++i) {
			baud = baud * 10 + u32(sp[i] - '0');
		}
		con.baud = baud;
	}
	if (!path.starts_with("/")) {
		u32 aliases;
		StrView target;
		if (c.b.by_path("/aliases", aliases) != fdt::Error::Ok ||
		    !get_str(c.b, aliases, path, target)) {
			return;
		}
		path = target;
	}
	u32 node;
	if (c.b.by_path(path, node) != fdt::Error::Ok || !c.b.okay(node) ||
	    !c.b.compatible(node, UART_COMPAT)) {
		return;
	}
	u32 ac, sc;
	c.b.parent_cells(node, ac, sc);
	Prop reg;
	bool got = false;
	if (get(c.b, node, "reg", reg)) {
		reg_pairs(reg, ac, sc, [&](u64 base, u64 size) {
			if (!got) {
				con.base = base;
				con.size = size;
				got = true;
			}
		});
	}
	if (!got) {
		return;
	}
	u32 v;
	con.reg_shift = get_u32(c.b, node, "reg-shift", v) && v < 8 ? u8(v) : 0;
	con.io_width = get_u32(c.b, node, "reg-io-width", v) && v <= 8 ? u8(v) : 1;
	get_u32(c.b, node, "clock-frequency", con.clock_hz);
	// Its interrupt, if it is one of the chosen controller's (read_irq_specs ran before).
	Prop irq;
	if (get(c.b, node, "interrupts", irq) && irq.len >= 4) {
		const u32 source = fdt::be32(irq.data);
		for (u32 i = 0; i < c.f.n_irq_specs; ++i) {
			con.irq = c.f.irq_specs[i].source == source ? source : con.irq;
		}
	}
	con.kind = ConsoleKind::Ns16550;
}

// ---- §4.15 facts for hardware objects ----------------------------------------------------

constexpr StrView OWNED_COMPAT[] = {
    "riscv,plic0", "sifive,plic-1.0.0", "spacemit,k1-plic", "riscv,aplic", "riscv,imsics",
    // timers and software interrupts
    "sifive,clint0", "riscv,clint0", "spacemit,k1-clint", "riscv,aclint-mtimer",
    "riscv,aclint-mswi", "riscv,aclint-sswi", "spacemit,k3-aclint-mtimer",
    "spacemit,k3-aclint-mswi", "spacemit,k3-aclint-sswi",
    // IOMMUs: the kernel's from P4, nobody's before
    "riscv,iommu", "spacemit,k3-iommu"};
constexpr StrView SRST_BROKEN_BOARDS[] = {"xunlong,orangepi-rv2", "ky,x1"};
constexpr MemRange K3_IOMMU = {0xC0F00000, 0x1000, 0, 0};
constexpr MemRange K3_APMU = {0xD4282000, 0x1000, 0, 0};

bool touches(const MemRange& r, u64 base, u64 size)
{
	return base < r.base + r.size && r.base < base + size;
}

// False when the ranges do not fit.
bool add_owned(BootFacts& f, u64 base, u64 size)
{
	if (size == 0 || base + size < base) {
		return true; // no such registers
	}
	const u64 lo = round_down(base, PAGE), hi = round_up(base + size, PAGE);
	for (u32 i = 0; i < f.owned_count; ++i) {
		if (lo >= f.owned[i].base && hi <= f.owned[i].base + f.owned[i].size) {
			return true;
		}
	}
	if (f.owned_count == MAX_OWNED) {
		return false;
	}
	f.owned[f.owned_count++] = {lo, hi - lo, 0, 0};
	return true;
}

// A node's status does not matter: M-mode's own controllers are `disabled` or `reserved`, and
// their registers are there all the same.
bool read_hardware(Ctx& c, u32 root)
{
	bool fits = true;
	auto bus = [&](u32 parent) {
		u32 ac, sc;
		c.b.own_cells(parent, ac, sc);
		children(c.b, parent, [&](u32 node) {
			Prop reg;
			if (!c.b.compatible(node, OWNED_COMPAT) || !get(c.b, node, "reg", reg)) {
				return;
			}
			if (!reg_pairs(reg, ac, sc,
			               [&](u64 base, u64 size) { fits &= add_owned(c.f, base, size); })) {
				c.ignored(node);
			}
		});
	};
	bus(root);
	u32 soc;
	if (c.b.by_path("/soc", soc) == fdt::Error::Ok) {
		bus(soc);
	}
	if (c.b.compatible(root, "spacemit,k3")) {
		fits &= add_owned(c.f, K3_IOMMU.base, K3_IOMMU.size); // the mainline tree has no node
		c.f.fw_ranges[c.f.fw_range_count++] = K3_APMU;
	}
	c.f.srst_broken = c.b.compatible(root, SRST_BROKEN_BOARDS);
	if (c.f.srst_broken && c.r) {
		c.r->add(ReportKind::SbiExtAbsent, Severity::Degraded, EID_SRST, 0, 1,
		         "SBI SRST hangs on this board");
	}
	return fits;
}

// A node that is not okay hides its subtree.
u32 count_devices(const Blob& b)
{
	u32 n = 0;
	b.walk([&](u32 node, u32) {
		if (!b.okay(node)) {
			return false;
		}
		Prop p;
		n += get(b, node, "reg", p) || get(b, node, "interrupts", p) ? 1 : 0;
		return true;
	});
	return n;
}

bool find_pcie(const Blob& b)
{
	bool found = false;
	b.walk([&](u32 node, u32) {
		if (found || !b.okay(node)) {
			return false;
		}
		if (b.prop_is(node, "device_type", "pci") || b.compatible(node, "pci-host-ecam-generic")) {
			found = true;
		}
		return !found;
	});
	return found;
}

} // namespace

// ---- §4.7 the command line ---------------------------------------------------------------

void parse_options(StrView line, Options& opt)
{
	opt = {};
	opt.panic_reset = 0xFF;
	auto number = [](StrView s, u32& out) {
		if (s.empty() || s.size() > 9) {
			return false;
		}
		u32 v = 0;
		for (char ch : s) {
			if (ch < '0' || ch > '9') {
				return false;
			}
			v = v * 10 + u32(ch - '0');
		}
		out = v;
		return true;
	};
	std::size_t i = 0;
	while (i < line.size()) {
		while (i < line.size() && line[i] == ' ') {
			++i;
		}
		std::size_t j = line.find(' ', i);
		if (j == StrView::npos) {
			j = line.size();
		}
		const StrView word = line.substr(i, j - i);
		i = j;
		const std::size_t eq = word.find('=');
		const StrView key = word.substr(0, eq);
		const StrView val = eq == StrView::npos ? StrView() : word.substr(eq + 1);
		u32 n;
		if (key == "kaos.console") {
			opt.console = val == "uart"   ? ConsoleChoice::Uart
			              : val == "sbi"  ? ConsoleChoice::Sbi
			              : val == "none" ? ConsoleChoice::None
			                              : opt.console;
		} else if (key == "kaos.vm") {
			opt.vm = val == "sv39" ? 39 : val == "sv48" ? 48 : opt.vm;
		} else if (key == "kaos.maxcpus") {
			if (number(val, n) && n >= 1 && n <= 64) {
				opt.maxcpus = n;
			}
		} else if (key == "kaos.intc") {
			opt.intc = val == "plic" ? IntcChoice::Plic : val == "aia" ? IntcChoice::Aia : opt.intc;
		} else if (key == "kaos.isa") {
			std::size_t k = 0;
			while (k < val.size()) {
				std::size_t e = val.find(',', k);
				if (e == StrView::npos) {
					e = val.size();
				}
				StrView name = val.substr(k, e - k);
				if (name.starts_with("+")) {
					name = name.substr(1);
				}
				if (!name.empty() && !ext_add_name(name, opt.isa_add)) {
					++opt.isa_unknown;
				}
				k = e + 1;
			}
		} else if (key == "kaos.cbom") {
			if (number(val, n) && n >= 16 && n <= 4096 && (n & (n - 1)) == 0) {
				opt.cbom = u16(n);
			}
		} else if (key == "kaos.watchdog") {
			if (number(val, n)) {
				opt.watchdog_s = n;
			}
		} else if (key == "kaos.contig") {
			if (number(val, n)) {
				opt.contig_mb = n;
			}
		} else if (key == "kaos.lease_quiesce_ms") {
			if (number(val, n)) {
				opt.lease_quiesce_ms = n;
			}
		} else if (key == "kaos.panic.reset") {
			if (val == "0" || val == "1") {
				opt.panic_reset = u8(val[0] - '0');
			}
		}
	}
}

// ---- parse -------------------------------------------------------------------------------

ParseResult parse(std::span<const u8> dtb, u64 boot_hart, BootFacts& out, Report* report)
{
	out = {};
	out.boot_hart = boot_hart;
	Blob b;
	if (fdt::Error e = Blob::open(dtb, b); e != fdt::Error::Ok) {
		return {Error::DtbInvalid, u8(e)};
	}
	if (fdt::Error e = b.validate(); e != fdt::Error::Ok) {
		return {Error::DtbInvalid, u8(e)};
	}
	out.dtb_size = b.total_size();

	Ctx c{b, out, report, 2, 1, {}};
	b.own_cells(Blob::ROOT, c.root_ac, c.root_sc);

	u32 chosen = 0;
	const bool has_chosen = b.by_path("/chosen", chosen) == fdt::Error::Ok;
	u32 root;
	out.qemu_virt = b.by_path("/", root) == fdt::Error::Ok && b.compatible(root, "riscv-virtio");
	if (!read_hardware(c, Blob::ROOT)) {
		return {Error::OwnedOverLimit, 0};
	}
	if (has_chosen) {
		StrView args;
		if (get_str(b, chosen, "bootargs", args)) {
			parse_options(args, out.opt);
		} else {
			parse_options("", out.opt);
		}
	} else {
		parse_options("", out.opt);
	}

	u32 cpus;
	if (b.by_path("/cpus", cpus) != fdt::Error::Ok) {
		return {Error::BootHartNotInDt, 0};
	}
	if (ParseResult r = read_harts(c, cpus); r.error != Error::Ok) {
		return r;
	}

	Prop tb;
	if (get(b, cpus, "timebase-frequency", tb) && fdt::read_u32_or_u64(tb, out.timebase_hz)) {
	} else {
		for (u32 i = 0; i < out.hart_count && out.timebase_hz == 0; ++i) {
			if (get(b, out.harts[i].node, "timebase-frequency", tb)) {
				fdt::read_u32_or_u64(tb, out.timebase_hz);
			}
		}
	}
	if (out.timebase_hz == 0) {
		return {Error::NoTimebase, 0};
	}

	read_ram(c);
	if (out.ram_count == 0) {
		return {Error::NoRam, 0};
	}
	if (!read_reserved(c)) {
		return {Error::ReservedOverLimit, 0};
	}
	if (has_chosen) {
		read_chosen(c, chosen);
	}

	if (Error e = read_intc(c); e != Error::Ok) {
		return {e, 0};
	}
	read_irq_specs(c);
	if (has_chosen) {
		read_console(c, chosen);
	}
	out.has_pcie = find_pcie(b);
	out.device_nodes = count_devices(b);
	return {Error::Ok, 0};
}

bool kernel_owned(const BootFacts& f, u64 base, u64 size)
{
	if (size == 0) {
		return false;
	}
	if (base + size < base) {
		return true;
	}
	for (u32 i = 0; i < f.owned_count; ++i) {
		if (touches(f.owned[i], base, size)) {
			return true;
		}
	}
	return f.panic_record_pa != 0 && touches({f.panic_record_pa, PAGE, 0, 0}, base, size);
}

u64 apply_span(BootFacts& f, u8 vm_mode, Report* report)
{
	if (f.ram_count == 0) {
		return 0;
	}
	u64 lo = f.ram[0].base;
	for (u32 i = 1; i < f.ram_count; ++i) {
		if (f.ram[i].base < lo) {
			lo = f.ram[i].base;
		}
	}
	const u64 base = round_down(lo, u64(1) << 30);
	const u64 limit = base + span_bytes(vm_mode);
	u32 m = 0;
	for (u32 i = 0; i < f.ram_count; ++i) {
		MemRange r = f.ram[i];
		const u64 end = r.base + r.size;
		if (r.base >= limit) {
			f.ram_dropped_bytes += r.size;
			if (report) {
				report->add(ReportKind::RamDropped, Severity::Degraded, 0, r.base, r.size,
				            "RAM %llx+%llx past the span", static_cast<unsigned long long>(r.base),
				            static_cast<unsigned long long>(r.size));
			}
			continue;
		}
		if (end > limit) {
			f.ram_dropped_bytes += end - limit;
			if (report) {
				report->add(ReportKind::RamDropped, Severity::Degraded, 0, limit, end - limit,
				            "RAM %llx+%llx past the span", static_cast<unsigned long long>(limit),
				            static_cast<unsigned long long>(end - limit));
			}
			r.size = limit - r.base;
		}
		f.ram[m++] = r;
	}
	f.ram_count = m;
	return base;
}

void check_initrd_overlap(BootFacts& f, u64 image_base, u64 image_size)
{
	if (f.initrd.size == 0) {
		return;
	}
	auto overlaps = [&](u64 b, u64 s) {
		return s != 0 && f.initrd.base < b + s && b < f.initrd.base + f.initrd.size;
	};
	if (overlaps(image_base, image_size) || overlaps(f.dtb_pa, f.dtb_size)) {
		f.initrd = {};
		f.initrd_rejected = true;
	}
}

void panic_record_place(BootFacts& f, u64 image_base, u64 image_size)
{
	constexpr u64 kPage = 4096, kQemuOffset = u64{112} << 20;
	if (f.panic_record_pa != 0 || f.ram_count == 0) {
		return;
	}
	const MemRange& bank = f.ram[0];
	const u64 end = bank.base + bank.size;
	u64 at = round_down(end, kPage) - kPage;
	if (f.qemu_virt && bank.base + kQemuOffset < at) {
		at = round_down(bank.base + kQemuOffset, kPage);
	}
	// Below whatever it touches, until it touches nothing.
	for (bool moved = true; moved;) {
		moved = false;
		const auto clear = [&](u64 b, u64 s) {
			if (s != 0 && at < b + s && b < at + kPage) {
				at = round_down(b, kPage) - kPage;
				moved = true;
			}
		};
		clear(image_base, image_size);
		clear(f.dtb_pa, f.dtb_size);
		clear(f.initrd.base, f.initrd.size);
		for (u32 i = 0; i < f.reserved_count; i++) {
			clear(f.reserved[i].base, f.reserved[i].size);
		}
		if (at < bank.base || at >= end) { // below the bank, or below 0
			return;
		}
	}
	f.panic_record_pa = at;
}

u32 wipe_rng_seed(std::span<u8> copy)
{
	Blob b;
	if (Blob::open(copy, b) != fdt::Error::Ok || b.validate() != fdt::Error::Ok) {
		return 0;
	}
	u32 chosen;
	Prop p;
	if (b.by_path("/chosen", chosen) != fdt::Error::Ok ||
	    b.prop(chosen, "rng-seed", p) != fdt::Error::Ok) {
		return 0;
	}
	u8* w = copy.data() + (p.data - copy.data());
	for (u32 i = 0; i < p.len; ++i) {
		w[i] = 0;
	}
	return p.len;
}

} // namespace kaos::boot
