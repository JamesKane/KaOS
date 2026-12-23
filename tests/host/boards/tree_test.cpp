// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `tree.rv2` (LLD-12.3 §8.1): the devicetree on the Orange Pi RV2's card, read by the kernel's
// reader and by the device manager's graph, and held against board.toml.
#include "../boot/facts_dump.hpp"
#include "../devices/graph_rig.hpp"
#include "facts/facts.hpp"

#include <algorithm>
#include <cstring>
#include <kaos/ktest/ktest.hpp>
#include <set>
#include <sstream>

using namespace kaos;
using kaos::boot::BootFacts;
using kaos::boot::MemRange;

namespace {

using Bytes = std::vector<uint8_t>;
constexpr uint64_t kGiB = uint64_t{1} << 30;
constexpr const char* kBoard = KAOS_SOURCE "/system/boot/boards/opi-rv2/";

Bytes load(const std::string& path)
{
	const std::string s = test::slurp(path);
	return {s.begin(), s.end()};
}
Bytes rv2()
{
	Bytes b = load(std::string(kBoard) + "opi-rv2.dtb");
#ifdef KAOS_TEST_FLAW_NO_RECORD
	constexpr std::string_view name = "kaos,panic-record";
	const auto at = std::search(b.begin(), b.end(), name.begin(), name.end());
	if (at != b.end()) {
		*at = 'x';
	}
#endif
	return b;
}

struct Facts {
	std::unique_ptr<BootFacts> f = std::make_unique<BootFacts>();
	boot::ParseResult result;
	explicit Facts(const Bytes& b) : result(boot::parse({b.data(), b.size()}, 0, *f, nullptr)) {}
};

// A number of board.toml's [script].
uint64_t script(const std::string& key)
{
	std::istringstream in(test::slurp(std::string(kBoard) + "board.toml"));
	for (std::string line; std::getline(in, line);) {
		if (line.starts_with(key + " ")) {
			return std::stoull(line.substr(line.find('"') + 1), nullptr, 16);
		}
	}
	return ~uint64_t{0};
}

struct Bank {
	uint64_t base, size;
};
// What boot.cmd's cp.b does: the firmware's cells over the first ones of /memory@0's reg.
Bytes with_memory(Bytes b, const std::vector<Bank>& banks)
{
	fdt::Blob blob;
	uint32_t node = 0;
	fdt::Prop reg;
	if (fdt::Blob::open(b, blob) != fdt::Error::Ok ||
	    blob.by_path("/memory@0", node) != fdt::Error::Ok ||
	    blob.prop(node, "reg", reg) != fdt::Error::Ok || reg.len != 32 || banks.size() > 2) {
		return {};
	}
	const size_t at = size_t(reg.data - b.data());
	size_t n = 0;
	for (const Bank& m : banks) {
		for (const uint64_t v : {m.base, m.size}) {
			for (int shift = 56; shift >= 0; shift -= 8) {
				b[at + n++] = uint8_t(v >> uint32_t(shift));
			}
		}
	}
	return b;
}

bool touches(const MemRange& m, uint64_t at)
{
	return at >= m.base && at < m.base + m.size;
}

} // namespace

KTEST_CASE(tree, facts)
{
	const Facts x(rv2());
	REQUIRE(x.result.error == boot::Error::Ok);
	const BootFacts& f = *x.f;
	CHECK_MSG(f.panic_record_pa == script("panic"), "the panic record's page is board.toml's");
	struct Want {
		uint64_t base, size;
		uint32_t flags;
	};
	const Want want[] = {{0, 0x8'0000, boot::MEM_NO_MAP},
	                     {0x700'0000, 0x1000, boot::MEM_NO_MAP},
	                     {0x7F70'0000, 0x90'0000, 0}};
	CHECK(f.reserved_count == 3 && f.reserved_ignored == 0);
	for (const Want& w : want) {
		CHECK(std::count_if(f.reserved, f.reserved + f.reserved_count, [&](const MemRange& m) {
			      return m.base == w.base && m.size == w.size && m.flags == w.flags;
		      }) == 1);
	}
	// Nothing is loaded onto a reservation, or above the memory that every board has.
	for (const char* key : {"kernel", "tree", "script", "env", "scratch", "bootfs"}) {
		const uint64_t at = script(key);
		CHECK_MSG(at < 2 * kGiB, key);
		CHECK_MSG(std::none_of(f.reserved, f.reserved + f.reserved_count,
		                       [&](const MemRange& m) { return touches(m, at); }),
		          key);
	}
	// It has room for what boot.cmd's `fdt resize` and booti add.
	CHECK(script("tree") + f.dtb_size + 0x2000 <= script("script"));
}

KTEST_CASE(tree, mainline)
{
	// The harts, the interrupt controller, the console: as in the blob that boot_test knows.
	const auto lines = [](const Bytes& b) {
		const Facts x(b);
		std::istringstream in(test::dump_facts(*x.f, x.result));
		std::set<std::string> all;
		for (std::string line; std::getline(in, line);) {
			const std::string word = line.substr(0, line.find(' '));
			if (word != "dtb_size" && word != "ram" && word != "reserved" &&
			    word != "panic_record" && word != "irq_specs" && word != "device_nodes") {
				all.insert(line);
			}
		}
		return all;
	};
	const auto ours = lines(rv2());
	CHECK(ours.size() > 20);
	const auto theirs = lines(load(KAOS_SOURCE "/tests/data/dtb/k1-orangepi-rv2.dtb"));
	static std::vector<std::string> other; // the messages outlive the case
	std::set_symmetric_difference(ours.begin(), ours.end(), theirs.begin(), theirs.end(),
	                              std::back_inserter(other));
	for (const std::string& line : other) {
		CHECK_MSG(false, line.c_str());
	}
}

KTEST_CASE(tree, memory)
{
	const auto total = [](const std::vector<Bank>& banks) {
		const Facts x(with_memory(rv2(), banks));
		uint64_t n = x.result.error == boot::Error::Ok ? 0 : 1;
		for (uint32_t i = 0; i < x.f->ram_count; i++) {
			n += x.f->ram[i].size;
		}
		return std::pair(x.f->ram_count, n);
	};
	CHECK(total({}) == std::pair(1U, 2 * kGiB)); // nothing copied
	CHECK(total({{0, 2 * kGiB}}) == std::pair(1U, 2 * kGiB));
	CHECK(total({{0, 2 * kGiB}, {0, 0}}) == std::pair(1U, 2 * kGiB));
	CHECK(total({{0, 2 * kGiB}, {4 * kGiB, 2 * kGiB}}) == std::pair(2U, 4 * kGiB));
	CHECK(total({{0, 2 * kGiB}, {4 * kGiB, 6 * kGiB}}) == std::pair(2U, 8 * kGiB));
}

KTEST_CASE(tree, watchdog)
{
	const std::string drivers = test::slurp(KAOS_SOURCE "/tests/host/devices/drivers.txt");
	test::Devices d(rv2(), drivers);
	const uint32_t i = d.at("/soc/watchdog@d4080000");
	const uint32_t clocks = d.at("/soc/system-controller@d4050000");
	REQUIRE(i != test::kNone && clocks != test::kNone);
	const auto& p = d.graph.part(i);
	CHECK(d.name(i) == "k1_wdt" && p.why == 0 && p.instances.size() == 1);
	CHECK(p.spec.mmio[0].base == 0xD408'0000 && p.spec.mmio[0].pages == 1);
	CHECK(p.spec.wires[0].first == 35 && p.spec.wires[0].count == 1);
	CHECK(p.inputs.size() == 4); // two clocks, the reset, the MPMU's register
	CHECK(p.providers.size() == 1 && p.providers[0] == clocks);
	// And it takes nothing from the others.
	const test::Devices before(load(KAOS_SOURCE "/tests/data/dtb/k1-orangepi-rv2.dtb"), drivers);
	CHECK(d.graph.parts() == before.graph.parts() + 1);
	for (uint32_t k = 0; k < d.graph.parts(); k++) {
		CHECK_MSG(d.graph.part(k).why == 0, d.name(k).c_str());
	}
}
