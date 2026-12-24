// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a network driver checks of its client (LLD-05.6 §8), without a system: net.checksum, and
// who has a buffer.
#include <cstdio>
#include <kaos/driver/net_core.hpp>
#include <kaos/ktest/ktest.hpp>
#include <memory>

using kaos::driver::NetCore;

namespace {

constexpr uint32_t kMtu = 1500, kAll = KAOS_NET_CHECKSUM_OUT | KAOS_NET_CHECKSUM_IN;

bool good(const kaos_net_frame& f, uint32_t offloads = kAll)
{
	return NetCore::check(f, offloads, kMtu) == KAOS_DEV_DONE;
}
kaos_net_frame frame(uint16_t offset, uint16_t length, bool checksum = false, uint16_t start = 0,
                     uint16_t at = 0)
{
	kaos_net_frame f{};
	f.offset = offset;
	f.length = length;
	f.flags = checksum ? uint16_t{KAOS_NET_CHECKSUM} : uint16_t{0};
	f.checksum_start = start;
	f.checksum_offset = at;
	return f;
}

} // namespace

// Every place of the two bytes near each end of frames of some lengths.
KTEST_CASE(net, checksum)
{
	for (const uint32_t length : {14U, 15U, 16U, 60U, 61U, 1514U, 1518U}) {
		for (uint32_t start = 0; start <= length + 4; start++) {
			for (uint32_t at = 0; at <= length + 4; at++) {
				const bool inside = start >= 14 && start + at + 2 <= length;
				if (good(frame(0, uint16_t(length), true, uint16_t(start), uint16_t(at))) !=
				    inside) {
					std::printf("FAIL a checksum at %u + %u of %u\n", start, at, length);
					CHECK(false);
					return;
				}
			}
		}
	}
	// Sums that do not fit in 16 bits.
	CHECK(!good(frame(0, 1514, true, 0xFFFF, 1)));
	CHECK(!good(frame(0, 1514, true, 0xFFFE, 0xFFFF)));
	CHECK(!good(frame(0, 1514, true, 14, 0xFFFF)));
	// Not agreed on; and fields without the flag.
	CHECK(!good(frame(0, 100, true, 34, 16), KAOS_NET_CHECKSUM_IN));
	CHECK(!good(frame(0, 100, false, 34, 0)));
	CHECK(!good(frame(0, 100, false, 0, 1)));
}

KTEST_CASE(net, bounds)
{
	CHECK(good(frame(0, 14)) && !good(frame(0, 13)) && !good(frame(0, 0)));
	CHECK(good(frame(0, 1518)) && !good(frame(0, 1519)));
	CHECK(good(frame(530, 1518)) && !good(frame(531, 1518)));
	CHECK(good(frame(2034, 14)) && !good(frame(2035, 14)));
	CHECK(!good(frame(0xFFFF, 0xFFFF)) && !good(frame(0xFFFF, 14)));
	for (uint32_t bit = 0; bit < 16; bit++) {
		if (1U << bit != KAOS_NET_CHECKSUM) {
			kaos_net_frame f = frame(0, 100);
			f.flags = uint16_t(1U << bit);
			CHECK(!good(f));
		}
	}
	const auto with = [](auto&& change) {
		kaos_net_frame f = frame(0, 100);
		change(f);
		return good(f);
	};
	CHECK(!with([](auto& f) { f.segment = 1; }) && !with([](auto& f) { f.header = 1; }));
	CHECK(!with([](auto& f) { f.vlan = 1; }) && !with([](auto& f) { f.hash = 1; }));
	CHECK(!with([](auto& f) { f.time_ns = 1; }));
}

KTEST_CASE(net, map)
{
	const auto core = std::make_unique<NetCore>();
	core->open(256);
	CHECK(core->take(0) && core->take(255));
	CHECK(!core->take(256) && !core->take(~0U));
	const bool twice = core->take(0);
	if (twice) {
		std::puts("FAIL a buffer taken twice");
	}
	CHECK(!twice);
	core->give(0);
	CHECK(core->take(0));
	core->open(256);
	CHECK(core->take(0) && core->take(255));
}
