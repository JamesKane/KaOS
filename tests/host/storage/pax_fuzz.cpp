// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `pax.fuzz` (LLD-06.9 §8): any bytes as an archive. The reader's buffer is as small as it may
// be and has its own allocation, so that a step over its end is seen.
#include "pax_fixture.hpp"

#include <memory>

using namespace kaos::test;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	constexpr size_t kBuffer = 2 * (pax::kPathMax + 1) + 512;
	const std::unique_ptr<u8[]> buffer(new u8[kBuffer]);
	SpanSource source({data, size});
	pax::Reader r(source, {buffer.get(), kBuffer});
	pax::Entry e;
	u8 piece[300];
	u64 sum = 0;
	for (pax::Got got = r.next(e); got == pax::Got::Member || got == pax::Got::Refused;
	     got = r.next(e)) {
		for (const u8 c : e.path) {
			sum += c;
		}
		for (const u8 c : e.link) {
			sum += c;
		}
		for (u32 i = 0; i < e.attributes; i++) {
			pax::Record record;
			if (!r.attribute(i, record)) {
				if (got == pax::Got::Member) {
					__builtin_trap(); // a member that was not refused has attributes that are good
				}
				continue;
			}
			for (const pax::Bytes part : {record.name, record.value, record.at}) {
				for (const u8 c : part) {
					sum += c;
				}
			}
		}
		if (got == pax::Got::Member && !pax::safe_path(e.path)) {
			__builtin_trap();
		}
		// Some members are read, some left for next() to skip.
		for (size_t n = (sum & 1) != 0 ? r.read(piece) : 0; n != 0; n = r.read(piece)) {
			sum += piece[0];
		}
	}
	return int(sum & 0);
}
