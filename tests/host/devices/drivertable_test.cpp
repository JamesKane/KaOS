// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The driver manifests and their table (LLD-05.3 §8).
#include <kaos/devices/device.h>
#include <kaos/devices/provider.h>
#include <kaos/drivertable/drivertable.hpp>
#include <kaos/ktest/ktest.hpp>
#include <memory>
#include <string>
#include <vector>

using namespace kaos::drivertable;

namespace {

struct Made {
	std::unique_ptr<Builder> b = std::make_unique<Builder>();
	std::vector<uint64_t> bytes = std::vector<uint64_t>(KAOS_DRIVERS_SIZE_MAX / 8);
	Error error;
	uint32_t size = 0;
	bool read(const std::string& text, const char* file = "m")
	{
		return parse({text.data(), text.size()}, file, *b, error);
	}
	bool finish()
	{
		size = b->finish(std::as_writable_bytes(std::span(bytes)), error);
		return size != 0;
	}
	const char* open(DriverTable& t) const
	{
		return DriverTable::open(std::as_bytes(std::span(bytes)).first(size), t);
	}
	bool refused(const std::string& text, uint32_t line, const char* what)
	{
		const bool good = read(text) && finish();
		if (good || error.line != line || !(kstd::StrView(error.text) == what)) {
			std::fprintf(stderr, "line %u: %s\n", error.line, error.text);
			return false;
		}
		return true;
	}
};

const char* const kAll = "# a comment\n"
                         "driver k1_emac\n"
                         "\timage     system/drivers/k1_emac\n"
                         "\tmatch     compatible spacemit,k1-emac   # and this\n"
                         "\tmatch     compatible a,zz\n"
                         "\tclass     network\n"
                         "\tclass     power\n"
                         "\tprovides  clocks reset\n"
                         "\tprovides  \ttime\n"
                         "\tfamily    yes\n"
                         "\tdma       yes\n"
                         "\trealtime  yes\n"
                         "\tsyscon    spacemit,apmu\n"
                         "\tignore    nvmem-cells\n"
                         "\tignore    interrupts\n"
                         "\tattach    60\n"
                         "\n"
                         "driver blk\r\n"
                         "\timage system/drivers/blk\n"
                         "\tmatch virtio 2\n"
                         "\tstop self\n";

} // namespace

KTEST_CASE(drivertable, round)
{
	Made m;
	std::string all = kAll;
	all.erase(all.find("\tprovides  \ttime\n"), 17);
	REQUIRE(m.read(all) && m.finish());
	DriverTable t;
	const char* const wrong = m.open(t);
	CHECK_MSG(wrong == nullptr, wrong);
	REQUIRE(t.count() == 2);
	CHECK(t.find("a,zz").driver == 0 && t.find("a,zz").line == 1);
	CHECK(t.find("spacemit,k1-emac").driver == 0 && t.find("spacemit,k1-emac").line == 0);
	CHECK(t.find("spacemit,k1-ema").driver == kNone && t.find("").driver == kNone);
	CHECK(t.find_virtio(2).driver == 1 && t.find_virtio(3).driver == kNone);
	const kaos_driver_record &e = t.driver(0), &b = t.driver(1);
	CHECK(t.name(0) == "k1_emac" && kstd::StrView(t.image(1)) == "system/drivers/blk");
	CHECK(e.flags == (uint32_t{KAOS_DRIVER_FAMILY} | KAOS_DRIVER_DMA | KAOS_DRIVER_REALTIME));
	CHECK(e.classes == (1U << KAOS_DEVICE_NETWORK | 1U << KAOS_DEVICE_POWER));
	CHECK(e.provides == (1U << KAOS_INPUT_CLOCK | uint32_t{KAOS_PROVIDES_RESET}));
	CHECK(e.stop == KAOS_DRIVER_STOP_SELF && e.attach_seconds == 60);
	CHECK(t.names_syscon(0, "spacemit,apmu") && !t.names_syscon(0, "nvmem-cells"));
	CHECK(t.ignores(0, "nvmem-cells") && t.ignores(0, "interrupts") && !t.ignores(1, "interrupts"));
	CHECK(b.flags == 0 && b.stop == KAOS_DRIVER_STOP_SELF && b.attach_seconds == 10);
	Made none;
	CHECK(none.finish() && none.open(t) == nullptr && t.count() == 0 &&
	      t.find("a").driver == kNone);
}

KTEST_CASE(drivertable, text)
{
	const std::string d = "driver a\n", i = "image x\n", c = "match compatible b\n";
	const struct {
		std::string text;
		uint32_t line;
		const char* what;
	} rows[] = {
	    {"image x\n", 1, "a key before the first `driver`"},
	    {d + "colour blue\n", 2, "an unknown key"},
	    {d + i + i, 3, "the key is there twice"},
	    {d + "image\n", 2, "a key without a value"},
	    {d + "image /x\n", 2, "a boot file has no `/` first"},
	    {d + "image x y\n", 2, "one value too many"},
	    {d + c, 1, "a driver without an `image`"},
	    {d + i, 1, "a driver without a `match`"},
	    {d + i + c + d, 4, "a driver of that name is there already"},
	    {"driver\n", 1, "`driver` takes one name of at most 31 of a-z, 0-9 and _"},
	    {"driver A\n", 1, "`driver` takes one name of at most 31 of a-z, 0-9 and _"},
	    {"driver a b\n", 1, "`driver` takes one name of at most 31 of a-z, 0-9 and _"},
	    {"driver " + std::string(32, 'a') + "\n", 1,
		 "`driver` takes one name of at most 31 of a-z, 0-9 and _"},
	    {d + "match compatible\n", 2, "`match` takes a kind and a value"},
	    {d + "match pci 1\n", 2, "the key has no such value"},
	    {d + "match virtio 0\n", 2, "not a virtio device id"},
	    {d + "class disks\n", 2, "the key has no such value"},
	    {d + "provides clocks x\n", 2, "the key has no such value"},
	    {d + "dma maybe\n", 2, "`yes` or `no`"},
	    {d + "attach 61\n", 2, "not a number of seconds from 1 to 60"},
	    {d + "attach 0\n", 2, "not a number of seconds from 1 to 60"},
	    {d + i + c + "dma yes\nstop none\n", 1,
		 "`dma` with `stop none`: each crash would lose memory"},
	    {d + i + c + "driver b\n" + i + "\n" + c, 7, "another `match` has that device"},
	    {d + "image \x01\n", 2, "a character that is not printable ASCII"},
	};
	for (const auto& r : rows) {
		CHECK_MSG(Made().refused(r.text, r.line, r.what), r.text.c_str());
	}
	Made m; // the error is in the file that has it
	std::string one(d), two("driver b\n");
	one.append(i).append(c);
	two.append(i).append("\n").append(c);
	REQUIRE(m.read(one, "one") && m.read(two, "two"));
	CHECK(!m.finish() && m.error.file == "two" && m.error.line == 4);
}
