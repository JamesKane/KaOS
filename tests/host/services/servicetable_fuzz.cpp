// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `init.table`, fuzzed (LLD-03.2 §8): any text is read or refused, and what is read holds together.
#include <cstdint>
#include <cstdlib>
#include <kaos/servicetable/servicetable.hpp>
#include <vector>

using namespace kaos::servicetable;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	static Entry entries[kServicesMax];
	const std::vector<char> text(data, data + size); // its end is ASan's to watch
	uint32_t count = 0;
	Error e;
	if (!parse({text.data(), text.size()}, Origin::Boot, entries, count, e)) {
		if (e.text == nullptr || count != 0) {
			std::abort();
		}
		return 0;
	}
	uint64_t done = 0;
	for (uint32_t round = 0; round < count; round++) { // an order exists
		for (uint32_t i = 0; i < count; i++) {
			done |= (entries[i].needs & ~done) == 0 ? uint64_t{1} << i : 0;
		}
	}
	if (count > kServicesMax || done != (count == 0 ? 0 : (uint64_t{1} << count) - 1)) {
		std::abort();
	}
	return 0;
}
