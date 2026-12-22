// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The host tests of LLD-01.6 §8: fdt_reader (golden facts per blob, and the reader itself),
// isa_parse, intc_select, ram_span, report_format, plus the command line and rng-seed wiping.
// Golden files: tests/host/boot/golden/<blob>.facts. KAOS_UPDATE_GOLDEN=1 rewrites them;
// KAOS_GOLDEN_DIR points the comparison elsewhere (the control does).
#include "../support/fdt_builder.hpp"
#include "facts/facts.hpp"
#include "facts/report.hpp"
#include "facts_dump.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <kaos/ktest/ktest.hpp>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace kaos::boot;
using kaos::test::FdtBuilder;

namespace {

std::vector<u8> load(const std::string& name)
{
	std::ifstream in(std::string(KAOS_TEST_DTB_DIR) + "/" + name, std::ios::binary);
	return std::vector<u8>(std::istreambuf_iterator<char>(in), {});
}

// BootFacts is ~17 KiB: keep it off the stack.
struct Parsed {
	std::unique_ptr<BootFacts> f = std::make_unique<BootFacts>();
	std::unique_ptr<Report> r = std::make_unique<Report>();
	ParseResult res{};
};

Parsed parse_bytes(const std::vector<u8>& b, u64 boot_hart = 0)
{
	Parsed p;
	p.res = parse(std::span<const u8>(b.data(), b.size()), boot_hart, *p.f, p.r.get());
	return p;
}

// A message that outlives the case, for CHECK_MSG.
const char* msg(const std::string& s)
{
	static char buf[8][256];
	static unsigned next;
	char* m = buf[next++ % 8];
	std::snprintf(m, 256, "%s", s.c_str());
	return m;
}

// Compares the blob's facts with its golden file; "" when they agree, else the first
// difference.
std::string golden(const std::string& blob)
{
	const std::vector<u8> bytes = load(blob);
	if (bytes.empty()) {
		return "cannot read tests/data/dtb/" + blob;
	}
	Parsed p = parse_bytes(bytes);
	const std::string got = kaos::test::dump_facts(*p.f, p.res);
	// NOLINTNEXTLINE(concurrency-mt-unsafe): test set-up, one thread
	const char* dir_env = std::getenv("KAOS_GOLDEN_DIR");
	const std::string dir = dir_env ? dir_env : KAOS_GOLDEN_DIR_DEFAULT;
	const std::string path = dir + "/" + blob.substr(0, blob.rfind('.')) + ".facts";
	// NOLINTNEXTLINE(concurrency-mt-unsafe): test set-up, one thread
	if (std::getenv("KAOS_UPDATE_GOLDEN")) {
		std::ofstream(path) << got;
		return "";
	}
	std::ifstream in(path);
	if (!in) {
		return "no golden file " + path;
	}
	std::stringstream want;
	want << in.rdbuf();
	if (want.str() == got) {
		return "";
	}
	std::istringstream a(want.str()), b(got);
	std::string la, lb;
	for (int n = 1;; ++n) {
		const bool ga = static_cast<bool>(std::getline(a, la)),
		           gb = static_cast<bool>(std::getline(b, lb));
		if (!ga && !gb) {
			return "differs";
		}
		if (la != lb || ga != gb) {
			return blob + " line " + std::to_string(n) + ": want '" + (ga ? la : "<end>") +
			       "' got '" + (gb ? lb : "<end>") + "'";
		}
	}
}

#define GOLDEN(blob)                                                                               \
	do {                                                                                           \
		const std::string d = golden(blob);                                                        \
		CHECK_MSG(d.empty(), msg(d));                                                              \
	} while (0)

} // namespace

// ---- fdt_reader: golden facts ----------------------------------------------------------------

KTEST_CASE(fdt_reader, qemu_plic_4)
{
	GOLDEN("qemu-virt-plic-4.dtb");
}
KTEST_CASE(fdt_reader, qemu_aia_4)
{
	GOLDEN("qemu-virt-aia-4.dtb");
}
KTEST_CASE(fdt_reader, qemu_rva22s64)
{
	GOLDEN("qemu-virt-rva22s64.dtb");
}
KTEST_CASE(fdt_reader, qemu_plic_4_args)
{
	GOLDEN("qemu-virt-plic-4-args.dtb");
}
KTEST_CASE(fdt_reader, k1_orangepi_rv2)
{
	GOLDEN("k1-orangepi-rv2.dtb");
}
KTEST_CASE(fdt_reader, k3_com260)
{
	GOLDEN("k3-com260-ifx.dtb");
}
KTEST_CASE(fdt_reader, k3_vendor)
{
	GOLDEN("k3-vendor-pico-itx.dtb");
}
KTEST_CASE(fdt_reader, rv2_uboot)
{
	GOLDEN("rv2-uboot-control.dtb");
}

// The facts the goldens encode, checked by name so a careless golden update is caught.
KTEST_CASE(fdt_reader, k3_vendor_a100s_excluded)
{
	Parsed p = parse_bytes(load("k3-vendor-pico-itx.dtb"));
	REQUIRE(p.res.error == Error::Ok);
	REQUIRE(p.f->hart_count == 16);
	for (u32 i = 0; i < 16; ++i) {
		CHECK(p.f->harts[i].hartid == i);
		CHECK(p.f->harts[i].usable == (i < 8 ? 1 : 0));
		if (i >= 8) {
			CHECK(p.f->harts[i].reason == HartReject::ClassMismatch);
		}
	}
	CHECK(p.f->cores == 8);
}

KTEST_CASE(fdt_reader, rv2_uboot_below_floor)
{
	Parsed p = parse_bytes(load("rv2-uboot-control.dtb"));
	CHECK(p.res.error == Error::BootHartUnusable);
	CHECK(HartReject(p.res.detail) == HartReject::BelowFloor);
}

KTEST_CASE(fdt_reader, rv2_uboot_with_kaos_isa)
{
	// §6: the bring-up line, `kaos.isa=+zicsr,+zifencei,+zba,+zbb kaos.cbom=64`, lifts the
	// same tree's boot hart to the floor and gives it a block size.
	Parsed p = parse_bytes(load("rv2-uboot-control.dtb"));
	REQUIRE(p.f->hart_count == 8);
	CHECK(!p.f->harts[0].ext_dt.contains(FLOOR));
	Options o;
	parse_options("kaos.isa=+zicsr,+zifencei,+zba,+zbb kaos.cbom=64", o);
	CHECK((p.f->harts[0].ext_dt | o.isa_add).contains(FLOOR));
	CHECK(o.cbom == 64 && o.isa_unknown == 0);
}

KTEST_CASE(fdt_reader, header_errors)
{
	std::vector<u8> good = FdtBuilder().begin("").end().finish();
	kaos::fdt::Blob b;
	CHECK(kaos::fdt::Blob::open(std::span<const u8>(good.data(), good.size()), b) ==
	      kaos::fdt::Error::Ok);
	CHECK(b.validate() == kaos::fdt::Error::Ok);
	auto open = [](std::vector<u8> v) {
		kaos::fdt::Blob x;
		return kaos::fdt::Blob::open(std::span<const u8>(v.data(), v.size()), x);
	};
	std::vector<u8> v = good;
	v[0] = 0;
	CHECK(open(v) == kaos::fdt::Error::BadMagic);
	CHECK(open(std::vector<u8>(good.begin(), good.begin() + 39)) == kaos::fdt::Error::Truncated);
	v = good;
	v[23] = 15; // version
	CHECK(open(v) == kaos::fdt::Error::BadVersion);
	v = good;
	v[27] = 18; // last_comp_version
	CHECK(open(v) == kaos::fdt::Error::BadVersion);
	v = good;
	v[19] = 4; // off_mem_rsvmap not 8-aligned
	CHECK(open(v) == kaos::fdt::Error::BadOffset);
	v = good;
	v[7] = static_cast<u8>(v.size() + 4); // totalsize past the buffer
	CHECK(open(v) == kaos::fdt::Error::Truncated);
	v = good;
	v[39] = 0xFC; // size_dt_struct huge
	CHECK(open(v) == kaos::fdt::Error::BadOffset);
}

KTEST_CASE(fdt_reader, paths_and_strings)
{
	std::vector<u8> v = FdtBuilder()
	                        .begin("")
	                        .u32s("#address-cells", {2})
	                        .begin("soc")
	                        .begin("serial@10000000")
	                        .str("compatible", {"vendor,x", "ns16550a"})
	                        .end()
	                        .end()
	                        .begin("cpus")
	                        .end()
	                        .end()
	                        .finish();
	kaos::fdt::Blob b;
	REQUIRE(kaos::fdt::Blob::open(std::span<const u8>(v.data(), v.size()), b) ==
	        kaos::fdt::Error::Ok);
	u32 n;
	CHECK(b.by_path("/soc/serial@10000000", n) == kaos::fdt::Error::Ok);
	CHECK(b.compatible(n, "ns16550a"));
	CHECK(!b.compatible(n, "ns16550"));
	u32 m;
	CHECK(b.by_path("/soc/serial", m) == kaos::fdt::Error::Ok && m == n);
	CHECK(b.by_path("/soc/serial@1", m) == kaos::fdt::Error::NotFound);
	CHECK(b.by_path("/cpus", m) == kaos::fdt::Error::Ok);
	CHECK(b.by_path("/", m) == kaos::fdt::Error::Ok && m == 0);
	u32 ac, sc;
	CHECK(b.parent_cells(n, ac, sc) == kaos::fdt::Error::Ok && ac == 2 && sc == 1);
}

// ---- isa_parse (§4.4.1) ----------------------------------------------------------------------

namespace {

struct IsaCase {
	const char* in;
	bool ok;
	const char* exts; // ext_list of the result, when ok
};

constexpr IsaCase ISA_CASES[] = {
    // The §4.4.1 table.
    {"rv64imafdcv", true, "i,m,a,f,d,c,v"},
    {"rv64gc_zba_zbb", true, "i,m,a,f,d,c,zicsr,zifencei,zba,zbb"},
    {"rv64imafdch_zic64b_zicbom_zicbop_zicboz_ziccamoa_ziccif_zicclsm_ziccrse_zicntr_zicsr_"
	 "zifencei_zihintntl_"
	 "zihintpause_zihpm_zmmul_za64rs_zaamo_zalrsc_zawrs_zfa_zca_zcd_zba_zbb_zbc_zbs_sdtrig_"
	 "shcounterenw_shgatpa_"
	 "shtvala_shvsatpa_shvstvala_shvstvecd_ssccptr_sscounterenw_ssstrict_sstc_sstvala_sstvecd_"
	 "ssu64xl_svadu_svvptc",
	 true,
	 "i,m,a,f,d,c,h,zicsr,zifencei,zba,zbb,zbc,zbs,zicbom,zicboz,zicbop,zicntr,zihpm,zihintpause,"
	 "zawrs,zfa,sstc,"
	 "svadu,zic64b,zaamo,zalrsc"},
    // Versions.
    {"rv64i2p1m2p0a2p1f2p2d2p2c2p0", true, "i,m,a,f,d,c"},
    {"rv64i2m2_zicsr2p0_zifencei2p0", true, "i,m,zicsr,zifencei"},
    {"rv64imac_zba1p0_zbb1", true, "i,m,a,c,zba,zbb"},
    {"rv64g", true, "i,m,a,f,d,zicsr,zifencei"},
    {"rv64gcv", true, "i,m,a,f,d,c,v,zicsr,zifencei"},
    {"RV64IMAFDC_ZICSR", true, "i,m,a,f,d,c,zicsr"},
    {"rv64imafdcbv", true, "i,m,a,f,d,c,v,zba,zbb,zbs"},
    {"rv64imafdcbv_zic64b_zicbom", true, "i,m,a,f,d,c,v,zba,zbb,zbs,zicbom,zic64b"},
    {"rv64i_zaamo_zalrsc", true, "i,a,zaamo,zalrsc"},
    {"rv64i_zaamo", true, "i,zaamo"},
    {"rv64imc_svpbmt_svinval_svnapot", true, "i,m,c,svpbmt,svinval,svnapot"},
    {"rv64i_ssaia_smaia", true, "i,ssaia,smaia"},
    {"rv64i_sscofpmf_sstc", true, "i,sstc,sscofpmf"},
    {"rv64i_zfh_zfhmin_zfa", true, "i,zfh,zfhmin,zfa"},
    {"rv64i_zkr_zkt_zvkt", true, "i,zkr,zkt,zvkt"},
    {"rv64i_zacas_zalasr_zawrs", true, "i,zawrs,zacas,zalasr"},
    {"rv64i_zicond_zihintpause", true, "i,zicond,zihintpause"},
    {"rv64i_svadu_svade", true, "i,svadu,svade"},
    {"rv64i", true, "i"},
    {"rv64", true, "-"},
    {"rv64e", true, "-"},
    {"rv64ih", true, "i,h"},
    // Unknown names are ignored.
    {"rv64imac_xtheadba_zfoo", true, "i,m,a,c"},
    {"rv64imac_zvl128b_zve64x", true, "i,m,a,c"},
    {"rv64i_za64rs", true, "i"},
    {"rv64iq", true, "i"},
    {"rv64imacq2p0", true, "i,m,a,c"},
    {"rv64izicsr", true, "i,zicsr"},
    {"rv64i_zicsr2", true, "i,zicsr"},
    {"rv64i_sv39", true, "i"},
    {"rv64i_zba_", false, ""}, // a trailing `_` is an empty component
	                           // Garbage.
    {"rv32imac", false, ""},
    {"rv64imac__zicsr", false, ""},
    {"rv64imac zicsr", false, ""},
    {"rv64imac-zicsr", false, ""},
    {"", false, ""},
    {"rv6", false, ""},
    {"riscv64", false, ""},
    {"rv64i_zic$r", false, ""},
    {"rv64imac,zicsr", false, ""},
    {"rv64i\tm", false, ""},
    {"rv64_", false, ""},
    {"rv64i__", false, ""},
    {"x86_64", false, ""},
    {"rv64i.m", false, ""},
    {"rv64I_ZBA_ZBB", true, "i,zba,zbb"},
    {"rv64imafdc_zicntr_zihpm", true, "i,m,a,f,d,c,zicntr,zihpm"},
    {"rv64imafdc_zbc_zbs", true, "i,m,a,f,d,c,zbc,zbs"},
    {"rv64imafdc_zicboz_zicbop", true, "i,m,a,f,d,c,zicboz,zicbop"},
    {"rv64gc_svinval_svpbmt_sstc_zicbom", true,
	 "i,m,a,f,d,c,zicsr,zifencei,zicbom,sstc,svpbmt,svinval"},
    {"rv64imafdcv_zvkt", true, "i,m,a,f,d,c,v,zvkt"},
    {"rv64imafdcvh", true, "i,m,a,f,d,c,v,h"},
};

} // namespace

KTEST_CASE(isa_parse, table)
{
	static_assert(sizeof(ISA_CASES) / sizeof(ISA_CASES[0]) >= 53,
	              "the table of §4.4.1 and 50 more");
	for (const IsaCase& c : ISA_CASES) {
		ExtSet s;
		u32 unknown = 0;
		const bool ok = parse_isa(c.in, s, unknown);
		CHECK_MSG(ok == c.ok, msg(std::string("parse ok wrong: ") + c.in));
		if (ok && c.ok) {
			CHECK_MSG(kaos::test::ext_list(s) == c.exts,
			          msg(std::string(c.in) + " gave " + kaos::test::ext_list(s)));
		}
	}
}

KTEST_CASE(isa_parse, floor_and_class)
{
	ExtSet s;
	u32 u = 0;
	CHECK(parse_isa("rv64gc_zba_zbb", s, u) && s.contains(FLOOR));
	CHECK(parse_isa("rv64imafdcv", s, u) && !s.contains(FLOOR));
	CHECK(ext_set(Ext::v).contains(ext_set(Ext::v)));
	CHECK(!(CLASS & ext_set(Ext::h)).empty());
}

// ---- intc_select (§4.12) ---------------------------------------------------------------------

KTEST_CASE(intc_select, qemu_plic_contexts)
{
	Parsed p = parse_bytes(load("qemu-virt-plic-4.dtb"));
	REQUIRE(p.res.error == Error::Ok);
	CHECK(p.f->intc.kind == IntcKind::Plic);
	REQUIRE(p.f->hart_count == 4);
	for (u32 i = 0; i < 4; ++i) {
		CHECK(p.f->harts[i].plic_s_context == 2 * i + 1);
	}
}

KTEST_CASE(intc_select, k1_s_context_after_m)
{
	// Mainline K1: M (11) and S (9) contexts both wired, S second.
	Parsed p = parse_bytes(load("k1-orangepi-rv2.dtb"));
	REQUIRE(p.res.error == Error::Ok);
	CHECK(p.f->intc.kind == IntcKind::Plic);
	REQUIRE(p.f->hart_count == 8);
	for (u32 i = 0; i < 8; ++i) {
		CHECK(p.f->harts[i].plic_s_context == 2 * i + 1);
	}
}

KTEST_CASE(intc_select, unwired_m_contexts)
{
	// The RV2 U-Boot tree's PLIC (an unwired M context, 0xffffffff, before each S context) on
	// harts that meet the floor: that tree's own harts stop parsing at BelowFloor first.
	FdtBuilder b;
	b.begin("").u32s("#address-cells", {2}).u32s("#size-cells", {2});
	b.begin("cpus")
	    .u32s("#address-cells", {1})
	    .u32s("#size-cells", {0})
	    .u32s("timebase-frequency", {24000000});
	for (u32 i = 0; i < 2; ++i) {
		b.begin("cpu@" + std::to_string(i))
		    .str("device_type", {"cpu"})
		    .u32s("reg", {i})
		    .str("riscv,isa", {"rv64gc_zba_zbb"})
		    .str("mmu-type", {"riscv,sv39"})
		    .begin("interrupt-controller")
		    .str("compatible", {"riscv,cpu-intc"})
		    .u32s("phandle", {10 + i})
		    .end()
		    .end();
	}
	b.end();
	b.begin("memory@0").str("device_type", {"memory"}).u32s("reg", {0, 0, 0, 0x80000000}).end();
	b.begin("soc").u32s("#address-cells", {2}).u32s("#size-cells", {2});
	b.begin("interrupt-controller@e0000000")
	    .str("compatible", {"riscv,plic0"})
	    .u32s("reg", {0, 0xe0000000, 0, 0x4000000})
	    .u32s("riscv,ndev", {159})
	    .u32s("interrupts-extended", {0xffffffff, 11, 10, 9, 0xffffffff, 11, 11, 9})
	    .end();
	b.end();
	b.end();
	Parsed p = parse_bytes(b.finish());
	REQUIRE(p.res.error == Error::Ok);
	CHECK(p.f->intc.kind == IntcKind::Plic);
	CHECK(p.f->harts[0].plic_s_context == 1);
	CHECK(p.f->harts[1].plic_s_context == 3);
}

KTEST_CASE(intc_select, qemu_aia)
{
	Parsed p = parse_bytes(load("qemu-virt-aia-4.dtb"));
	REQUIRE(p.res.error == Error::Ok);
	CHECK(p.f->intc.kind == IntcKind::AiaMsi);
	CHECK(p.f->intc.aplic_sources == 96);
	for (u32 i = 0; i < p.f->hart_count; ++i) {
		CHECK(p.f->harts[i].imsic_s_file_pa == p.f->intc.imsic_base[0] + u64{4096} * i);
	}
}

KTEST_CASE(intc_select, k3_aia)
{
	Parsed p = parse_bytes(load("k3-com260-ifx.dtb"));
	REQUIRE(p.res.error == Error::Ok);
	CHECK(p.f->intc.kind == IntcKind::AiaMsi);
}

namespace {

// A one-hart machine with an S-level IMSIC and an APLIC; `direct` gives the APLIC
// interrupts-extended (direct mode) instead of msi-parent.
std::vector<u8> aia_tree(bool direct, bool with_plic)
{
	FdtBuilder b;
	b.begin("").u32s("#address-cells", {2}).u32s("#size-cells", {2});
	b.begin("cpus")
	    .u32s("#address-cells", {1})
	    .u32s("#size-cells", {0})
	    .u32s("timebase-frequency", {10000000});
	b.begin("cpu@0")
	    .str("device_type", {"cpu"})
	    .u32s("reg", {0})
	    .str("riscv,isa", {"rv64gc_zba_zbb"})
	    .str("mmu-type", {"riscv,sv39"})
	    .begin("interrupt-controller")
	    .str("compatible", {"riscv,cpu-intc"})
	    .u32s("#interrupt-cells", {1})
	    .u32s("phandle", {1})
	    .end()
	    .end();
	b.end();
	b.begin("memory@80000000")
	    .str("device_type", {"memory"})
	    .u32s("reg", {0, 0x80000000, 0, 0x10000000})
	    .end();
	b.begin("soc").u32s("#address-cells", {2}).u32s("#size-cells", {2});
	b.begin("imsics@28000000")
	    .str("compatible", {"riscv,imsics"})
	    .u32s("reg", {0, 0x28000000, 0, 0x1000})
	    .u32s("interrupts-extended", {1, 9})
	    .u32s("riscv,num-ids", {255})
	    .u32s("phandle", {2})
	    .end();
	b.begin("aplic@d000000")
	    .str("compatible", {"riscv,aplic"})
	    .u32s("reg", {0, 0xd000000, 0, 0x8000})
	    .u32s("riscv,num-sources", {96})
	    .u32s("#interrupt-cells", {2})
	    .u32s("phandle", {3});
	if (direct) {
		b.u32s("interrupts-extended", {1, 9});
	} else {
		b.u32s("msi-parent", {2});
	}
	b.end();
	if (with_plic) {
		b.begin("plic@c000000")
		    .str("compatible", {"riscv,plic0"})
		    .u32s("reg", {0, 0xc000000, 0, 0x600000})
		    .u32s("riscv,ndev", {95})
		    .u32s("interrupts-extended", {1, 11, 1, 9})
		    .u32s("#interrupt-cells", {1})
		    .u32s("phandle", {4})
		    .end();
	}
	b.begin("uart@10000000")
	    .str("compatible", {"ns16550a"})
	    .u32s("reg", {0, 0x10000000, 0, 0x100})
	    .u32s("interrupt-parent", {3})
	    .u32s("interrupts", {10, 4})
	    .end();
	b.end();
	b.end();
	return b.finish();
}

} // namespace

KTEST_CASE(intc_select, direct_aplic_rejected)
{
	Parsed p = parse_bytes(aia_tree(true, true));
	REQUIRE(p.res.error == Error::Ok);
	CHECK(p.f->intc.kind == IntcKind::Plic);
	CHECK((p.f->intc.rejected & AplicDirect) != 0);
	Parsed q = parse_bytes(aia_tree(true, false));
	CHECK(q.res.error == Error::NoIntc);
}

KTEST_CASE(intc_select, msi_aplic_and_irq_types)
{
	Parsed p = parse_bytes(aia_tree(false, true));
	REQUIRE(p.res.error == Error::Ok);
	CHECK(p.f->intc.kind == IntcKind::AiaMsi);
	CHECK(p.f->harts[0].imsic_s_file_pa == 0x28000000);
	REQUIRE(p.f->n_irq_specs == 1);
	CHECK(p.f->irq_specs[0].source == 10 && p.f->irq_specs[0].dt_type == 4);
}

// ---- ram_span (§4.6) -------------------------------------------------------------------------

namespace {

std::vector<u8> ram_tree(std::initializer_list<u32> reg, bool with_rsv = false)
{
	FdtBuilder b;
	b.begin("").u32s("#address-cells", {2}).u32s("#size-cells", {2});
	b.begin("cpus")
	    .u32s("#address-cells", {1})
	    .u32s("#size-cells", {0})
	    .u32s("timebase-frequency", {1000000});
	b.begin("cpu@0")
	    .str("device_type", {"cpu"})
	    .u32s("reg", {0})
	    .str("riscv,isa", {"rv64gc_zba_zbb"})
	    .str("mmu-type", {"riscv,sv48"})
	    .begin("interrupt-controller")
	    .str("compatible", {"riscv,cpu-intc"})
	    .u32s("phandle", {1})
	    .end()
	    .end();
	b.end();
	b.begin("memory@0").str("device_type", {"memory"}).u32s("reg", reg).end();
	if (with_rsv) {
		b.begin("reserved-memory")
		    .u32s("#address-cells", {2})
		    .u32s("#size-cells", {2})
		    .empty("ranges");
		b.begin("opensbi@80000000").u32s("reg", {0, 0x80000000, 0, 0x80000}).empty("no-map").end();
		b.begin("cma").u32s("size", {0, 0x1000000}).end();
		b.begin("panic@8ffff000")
		    .str("compatible", {"kaos,panic-record"})
		    .u32s("reg", {0, 0x8ffff000, 0, 0x1000})
		    .end();
		b.end();
		b.memreserve(0x84000000, 0x2000);
	}
	b.begin("soc").u32s("#address-cells", {2}).u32s("#size-cells", {2});
	b.begin("plic@c000000")
	    .str("compatible", {"riscv,plic0"})
	    .u32s("reg", {0, 0xc000000, 0, 0x600000})
	    .u32s("interrupts-extended", {1, 9})
	    .end();
	b.end();
	b.end();
	return b.finish();
}

} // namespace

KTEST_CASE(ram_span, merge_and_round)
{
	// [0x80000800, 0xfffff800) and [4 GiB, +1 GiB) do not touch: two ranges, each rounded
	// inward; a range inside the first merges into it.
	Parsed p = parse_bytes(
	    ram_tree({0, 0x80000800, 0, 0x7ffff000, 1, 0, 0, 0x40000000, 0, 0x90000000, 0, 0x1000}));
	REQUIRE(p.res.error == Error::Ok);
	REQUIRE(p.f->ram_count == 2);
	CHECK(p.f->ram[0].base == 0x80001000 && p.f->ram[0].size == 0x7fffe000);
	CHECK(p.f->ram[1].base == 0x100000000 && p.f->ram[1].size == 0x40000000);
	// Ending exactly at 4 GiB, the first touches the second: one range.
	Parsed q = parse_bytes(ram_tree({0, 0x80000800, 0, 0x7ffff800, 1, 0, 0, 0x40000000}));
	REQUIRE(q.f->ram_count == 1);
	CHECK(q.f->ram[0].base == 0x80001000 && q.f->ram[0].size == 0xbffff000);
	Parsed t = parse_bytes(ram_tree({0, 0x80000000, 0, 0x1000, 0, 0x80001000, 0, 0x1000}));
	REQUIRE(t.f->ram_count == 1);
	CHECK(t.f->ram[0].size == 0x2000);
}

KTEST_CASE(ram_span, reservations)
{
	Parsed p = parse_bytes(ram_tree({0, 0x80000000, 0, 0x10000000}, true));
	REQUIRE(p.res.error == Error::Ok);
	REQUIRE(p.f->reserved_count == 3);
	CHECK(p.f->reserved[0].base == 0x84000000 && p.f->reserved[0].flags == MEM_MEMRESERVE);
	CHECK(p.f->reserved[1].base == 0x80000000 && p.f->reserved[1].flags == MEM_NO_MAP);
	CHECK(p.f->reserved[2].flags == 0);
	CHECK(p.f->reserved_ignored == 1);
	CHECK(p.f->panic_record_pa == 0x8ffff000);
	CHECK(p.r->count() == 1 && p.r->entry(0).kind == KAOS_REPORT_RESERVED_IGNORED);
}

// LLD-01.6 §4.15: what a root lease does not cover, by board.
KTEST_CASE(hardware_facts, boards)
{
	Parsed q = parse_bytes(load("qemu-virt-aia-4.dtb"));
	REQUIRE(q.res.error == Error::Ok);
	CHECK(q.f->owned_count == 5); // two APLICs, two IMSICs, the CLINT
	CHECK(kernel_owned(*q.f, 0x2000000, 1) && kernel_owned(*q.f, 0xc000000, 4096));
	CHECK(!kernel_owned(*q.f, 0x10001000, 4096)); // the first virtio device
	CHECK(q.f->fw_range_count == 0 && !q.f->srst_broken);

	Parsed k1 = parse_bytes(load("k1-orangepi-rv2.dtb"));
	CHECK(kernel_owned(*k1.f, 0xe0000000, 4096) && kernel_owned(*k1.f, 0xe4000000, 4096));
	CHECK(k1.f->srst_broken && k1.f->fw_range_count == 0);
	CHECK(k1.r->count() >= 1 && k1.r->entry(0).kind == KAOS_REPORT_SBI_EXT_ABSENT);
	CHECK(parse_bytes(load("rv2-uboot-control.dtb")).f->srst_broken);

	for (const char* blob : {"k3-com260-ifx.dtb", "k3-vendor-pico-itx.dtb"}) {
		Parsed k3 = parse_bytes(load(blob));
		CHECK(kernel_owned(*k3.f, 0xe0400000, 4096) && kernel_owned(*k3.f, 0xe0804000, 4096));
		CHECK(kernel_owned(*k3.f, 0xc0f00000, 4096)); // in one tree a disabled node, in one none
		REQUIRE(k3.f->fw_range_count == 1);
		CHECK(k3.f->fw_ranges[0].base == 0xd4282000 && k3.f->fw_ranges[0].size == 4096);
		CHECK(!kernel_owned(*k3.f, 0xd4282000, 4096) && !k3.f->srst_broken);
	}
	// M-mode's own controllers count, though their nodes are `reserved`.
	CHECK(kernel_owned(*parse_bytes(load("k3-com260-ifx.dtb")).f, 0xf1000000, 4096));
}

KTEST_CASE(hardware_facts, ranges)
{
	Parsed p = parse_bytes(ram_tree({0, 0x80000000, 0, 0x10000000}, true));
	REQUIRE(p.res.error == Error::Ok);
	const BootFacts& f = *p.f;
	REQUIRE(f.owned_count == 1); // the PLIC, 0xc000000 to 0xc600000
	CHECK(!kernel_owned(f, 0xbfff000, 0x1000) && kernel_owned(f, 0xbfff000, 0x1001));
	CHECK(kernel_owned(f, 0xc5fffff, 1) && !kernel_owned(f, 0xc600000, 0x1000));
	CHECK(kernel_owned(f, 0, 0x100000000));      // around it
	CHECK(kernel_owned(f, 0x8ffff800, 8));       // the panic record's page
	CHECK(kernel_owned(f, 0x10000000, ~u64(0))); // a range that wraps
	CHECK(!kernel_owned(f, 0xc000000, 0));

	auto tree = [](u32 n) {
		FdtBuilder b;
		b.begin("").u32s("#address-cells", {1}).u32s("#size-cells", {1});
		for (u32 i = 0; i < n; ++i) {
			b.begin("clint@" + std::to_string(i))
			    .str("compatible", {"riscv,clint0"})
			    .u32s("reg", {0x2000800 + i * 0x10000, 0x1000})
			    .end();
		}
		b.end();
		return parse_bytes(b.finish());
	};
	Parsed full = tree(16);
	CHECK(full.f->owned_count == 16 && full.res.error != Error::OwnedOverLimit);
	CHECK(full.f->owned[0].base == 0x2000000 && full.f->owned[0].size == 0x2000); // whole pages
	CHECK(tree(17).res.error == Error::OwnedOverLimit);
}

// HLD-01 §4.15's places for the panic record, clear of whatever is there.
KTEST_CASE(ram_span, panic_record_place)
{
	const auto facts = [](u64 size) {
		auto f = std::make_unique<BootFacts>();
		f->ram[0] = {0x80000000, size, 0, 0};
		f->ram_count = 1;
		return f;
	};
	auto f = facts(0x10000000);
	panic_record_place(*f, 0x80200000, 0x400000);
	CHECK(f->panic_record_pa == 0x8ffff000);
	panic_record_place(*f, 0x8f000000, 0x1000000); // it stays where it is
	CHECK(f->panic_record_pa == 0x8ffff000);
	f = facts(0x10000000);
	f->qemu_virt = true;
	panic_record_place(*f, 0x80200000, 0x400000);
	CHECK(f->panic_record_pa == 0x87000000);
	f = facts(0x10000000);
	f->dtb_pa = 0x8fffe800; // the last page; then the initrd just below, then a reservation
	f->dtb_size = 0x1800;
	f->initrd = {0x8fff0000, 0xe000, 0, 0};
	f->reserved[0] = {0x8ffef800, 0x800, 0, 0};
	f->reserved_count = 1;
	panic_record_place(*f, 0x80200000, 0x400000);
	CHECK(f->panic_record_pa == 0x8ffee000);
	f = facts(0x400000);
	panic_record_place(*f, 0x80000000, 0x400000); // no room
	CHECK(f->panic_record_pa == 0);
}

KTEST_CASE(ram_span, beyond_span_dropped)
{
	// 2 GiB at 2 GiB, then 256 GiB from 64 GiB: Sv39's 128 GiB span from base 2 GiB keeps
	// [64, 130) GiB of the second range.
	Parsed p = parse_bytes(ram_tree({0, 0x80000000, 0, 0x80000000, 0x10, 0, 0x40, 0}));
	REQUIRE(p.res.error == Error::Ok);
	const u64 base = apply_span(*p.f, 39, p.r.get());
	CHECK(base == 0x80000000);
	REQUIRE(p.f->ram_count == 2);
	const u64 limit = 0x80000000ull + (128ull << 30);
	CHECK(p.f->ram[1].base + p.f->ram[1].size == limit);
	CHECK(p.f->ram_dropped_bytes == (0x10ull << 32) + (0x40ull << 32) - limit);
	CHECK(p.r->count() == 1 && p.r->entry(0).kind == KAOS_REPORT_RAM_DROPPED);
	// Sv48 keeps it all.
	Parsed q = parse_bytes(ram_tree({0, 0x80000000, 0, 0x80000000, 0x10, 0, 0x40, 0}));
	apply_span(*q.f, 48, nullptr);
	CHECK(q.f->ram_dropped_bytes == 0);
}

KTEST_CASE(ram_span, k3_base)
{
	Parsed p = parse_bytes(load("k3-com260-ifx.dtb"));
	REQUIRE(p.res.error == Error::Ok);
	CHECK(apply_span(*p.f, 39, nullptr) == 0x100000000ull);
}

KTEST_CASE(ram_span, no_ram)
{
	Parsed p = parse_bytes(ram_tree({0, 0x80000000, 0, 0}));
	CHECK(p.res.error == Error::NoRam);
}

// ---- report_format (§3.4) --------------------------------------------------------------------

KTEST_CASE(report_format, layout)
{
	static_assert(sizeof(kaos_report_header) == 64 && sizeof(kaos_report_entry) == 64);
	static_assert(offsetof(kaos_report_header, boot_ns) == 24 &&
	              offsetof(kaos_report_header, vm_mode) == 32);
	static_assert(offsetof(kaos_report_header, harts_seen) == 44 &&
	              offsetof(kaos_report_header, reserved) == 48);
	static_assert(offsetof(kaos_report_entry, subject) == 4 && offsetof(kaos_report_entry, a) == 8);
	static_assert(offsetof(kaos_report_entry, b) == 16 && offsetof(kaos_report_entry, text) == 24);
	static_assert(sizeof(ReportPages) == std::size_t{4} * 4096);
	const char magic[] = "KAOSRPT1";
	u64 m = 0;
	std::memcpy(&m, magic, 8);
	CHECK(m == KAOS_REPORT_MAGIC);
}

KTEST_CASE(report_format, round_trip)
{
	auto r = std::make_unique<Report>();
	r->add(ReportKind::Hart, Severity::Info, 3, 1, 0, "hart %u core %u", 3u, 1u);
	r->add(ReportKind::ExtAbsent, Severity::Degraded, u32(Ext::svpbmt), 0, 0, "%s",
	       "no Svpbmt: no WriteCombine/Uncached RAM");
	r->freeze({123, 39, 1, 1, 4, 4});
	r->add(ReportKind::Hart, Severity::Info, 0, 0, 0, "after freeze");
	CHECK(r->count() == 2);
	const ReportPages& pg = r->pages();
	CHECK(pg.header.magic == KAOS_REPORT_MAGIC && pg.header.entry_count == 2 &&
	      pg.header.boot_ns == 123);
	CHECK(pg.header.vm_mode == 39 && pg.header.cores_started == 4);
	CHECK(pg.entries[0].kind == KAOS_REPORT_HART && pg.entries[0].subject == 3);
	CHECK(std::strcmp(pg.entries[0].text, "hart 3 core 1") == 0);
	CHECK(std::strlen(pg.entries[1].text) == 39); // truncated to the 40-byte field
	std::vector<std::string> lines;
	r->summary([](const char* l, u32 n,
	              void* ctx) { static_cast<std::vector<std::string>*>(ctx)->emplace_back(l, n); },
	           &lines);
	REQUIRE(lines.size() == 1);
	CHECK(lines[0].rfind("platform degraded: EXT_ABSENT no Svpbmt", 0) == 0);
}

KTEST_CASE(report_format, truncation)
{
	auto r = std::make_unique<Report>();
	for (u32 i = 0; i < 300; ++i) {
		r->add(ReportKind::Hart, Severity::Info, i, 0, 0, "hart %u", i);
	}
	CHECK(r->count() == 255);
	CHECK(r->entry(253).subject == 253);
	CHECK(r->entry(254).kind == KAOS_REPORT_TRUNCATED);
}

KTEST_CASE(report_format, facts_entries)
{
	Parsed p = parse_bytes(load("qemu-virt-rva22s64.dtb"));
	REQUIRE(p.res.error == Error::Ok);
	auto r = std::make_unique<Report>();
	report_facts(*p.f, *r);
	bool sstc_absent = false, iommu = false;
	for (u32 i = 0; i < r->count(); ++i) {
		const kaos_report_entry& e = r->entry(i);
		if (e.kind == KAOS_REPORT_EXT_ABSENT && e.subject == u32(Ext::sstc)) {
			sstc_absent = e.severity == u8(Severity::Degraded);
		}
		if (e.kind == KAOS_REPORT_IOMMU) {
			iommu = e.severity == u8(Severity::Unsupported);
		}
	}
	CHECK(sstc_absent); // rva22s64 has no Sstc
	CHECK(iommu);
}

KTEST_CASE(report_format, formatter)
{
	char b[32];
	CHECK(format(b, sizeof b, "%d %u %x", -5, 7u, 255u) == 7 && std::strcmp(b, "-5 7 ff") == 0);
	CHECK(format(b, sizeof b, "%llx", 0x123456789abcdefull) == 15);
	CHECK(format(b, 4, "%s", "abcdef") == 3 && std::strcmp(b, "abc") == 0);
	CHECK(format(b, sizeof b, "100%%") == 4 && std::strcmp(b, "100%") == 0);
	// Zero-padded width (the boot lines' 16-digit hex), never truncating a longer number.
	CHECK(format(b, sizeof b, "0x%016llx", 0x80200000ull) == 18 &&
	      std::strcmp(b, "0x0000000080200000") == 0);
	CHECK(format(b, sizeof b, "%04u|%02x", 7u, 0x1234u) == 9 && std::strcmp(b, "0007|1234") == 0);
	CHECK(format(b, sizeof b, "%016llx", ~0ull) == 16 && std::strcmp(b, "ffffffffffffffff") == 0);
}

// ---- command line and rng-seed (§4.7, §4.8) --------------------------------------------------

KTEST_CASE(cmdline, options)
{
	Options o;
	parse_options(
	    "console=ttyS0  kaos.vm=sv48 kaos.maxcpus=3 kaos.isa=+zkr,+bogus kaos.cbom=64 "
	    "kaos.intc=aia kaos.console=sbi kaos.watchdog=30 kaos.panic.reset=1 kaos.maxcpus=99 "
	    "kaos.lease_quiesce_ms=50",
	    o);
	CHECK(o.vm == 48 && o.maxcpus == 3 && o.cbom == 64 && o.intc == IntcChoice::Aia);
	CHECK(o.console == ConsoleChoice::Sbi && o.watchdog_s == 30 && o.panic_reset == 1);
	CHECK(o.lease_quiesce_ms == 50);
	CHECK(o.isa_add.has(Ext::zkr) && o.isa_unknown == 1);
	parse_options("kaos.cbom=48 kaos.vm=sv57 kaos.maxcpus=0", o);
	CHECK(o.cbom == 0 && o.vm == 0 && o.maxcpus == 0 && o.panic_reset == 0xFF);
}

KTEST_CASE(cmdline, applied_from_tree)
{
	Parsed p = parse_bytes(load("qemu-virt-plic-4-args.dtb"));
	REQUIRE(p.res.error == Error::Ok);
	CHECK(p.f->cores == 3);
	CHECK(p.f->harts[3].reason == HartReject::OverLimit);
	CHECK(p.f->harts[0].ext.has(Ext::zkr) && !p.f->harts[0].ext_dt.has(Ext::zkr));
	CHECK(p.f->initrd.size != 0 && !p.f->initrd_rejected);
}

KTEST_CASE(cmdline, truncated)
{
	const std::string longline(2000, 'x');
	FdtBuilder b;
	b.begin("").u32s("#address-cells", {2}).u32s("#size-cells", {2});
	b.begin("chosen").str("bootargs", {longline}).end();
	b.begin("cpus").u32s("#address-cells", {1}).u32s("timebase-frequency", {1});
	b.begin("cpu@0")
	    .str("device_type", {"cpu"})
	    .u32s("reg", {0})
	    .str("riscv,isa", {"rv64gc_zba_zbb"})
	    .str("mmu-type", {"riscv,sv39"})
	    .begin("intc")
	    .str("compatible", {"riscv,cpu-intc"})
	    .u32s("phandle", {1})
	    .end()
	    .end();
	b.end();
	b.begin("memory@0")
	    .str("device_type", {"memory"})
	    .u32s("reg", {0, 0x80000000, 0, 0x1000000})
	    .end();
	b.begin("plic").str("compatible", {"riscv,plic0"}).u32s("interrupts-extended", {1, 9}).end();
	b.end();
	Parsed p = parse_bytes(b.finish());
	REQUIRE(p.res.error == Error::Ok);
	CHECK(p.f->cmdline_truncated && p.f->cmdline_len == CMDLINE_MAX - 1 &&
	      p.f->cmdline[CMDLINE_MAX - 1] == 0);
}

KTEST_CASE(rng_seed, wiped_in_copy)
{
	std::vector<u8> b = load("qemu-virt-plic-4.dtb");
	REQUIRE(!b.empty());
	const std::vector<u8> orig = b;
	Parsed before = parse_bytes(b);
	REQUIRE(before.f->rng_seed_len == 32);
	const u32 n = wipe_rng_seed(std::span<u8>(b.data(), b.size()));
	CHECK(n == 32);
	CHECK(b.size() == orig.size());
	u32 changed = 0;
	for (std::size_t i = 0; i < b.size(); ++i) {
		if (b[i] != orig[i]) {
			++changed;
			CHECK(b[i] == 0);
		}
	}
	CHECK(changed > 0 && changed <= 32);
	Parsed after = parse_bytes(b);
	REQUIRE(after.res.error == Error::Ok && after.f->rng_seed_len == 32);
	for (u32 i = 0; i < 32; ++i) {
		CHECK(after.f->rng_seed[i] == 0);
	}
}
