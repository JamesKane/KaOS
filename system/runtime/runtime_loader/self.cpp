// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The loader's own relocations (LLD-10.5 §4.4), before anything else of it can run: no global, no
// call out of this file. check-self-reloc keeps the kinds to these two. `init` uses it as well.
#include <kaos/elf/format.hpp>

using namespace kaos::elf;

extern "C" [[gnu::visibility("hidden")]] void rld_relocate_self(u64 base, const Dyn* table)
{
	u64 rela = base, rela_size = 0, relr = base, relr_size = 0;
	for (; table->tag != kDtNull; table++) {
		// An if for each: a switch may become a table of addresses, which are not right yet.
		if (table->tag == kDtRela) {
			rela = base + table->value;
		}
		if (table->tag == kDtRelaSz) {
			rela_size = table->value;
		}
		if (table->tag == kDtRelr) {
			relr = base + table->value;
		}
		if (table->tag == kDtRelrSz) {
			relr_size = table->value;
		}
	}
	const auto* const r = reinterpret_cast<const Rela*>(rela);
	for (u64 i = 0; i < rela_size / sizeof(Rela); i++) {
		*reinterpret_cast<volatile u64*>(base + r[i].offset) = base + static_cast<u64>(r[i].addend);
	}
	const auto* const e = reinterpret_cast<const u64*>(relr);
	auto* where = reinterpret_cast<volatile u64*>(base);
	for (u64 i = 0; i < relr_size / sizeof(u64); i++) {
		if ((e[i] & 1) == 0) {
			where = reinterpret_cast<volatile u64*>(base + e[i]);
			*where = *where + base;
			where++;
			continue;
		}
		for (u32 bit = 0; bit < 63; bit++) {
			if ((e[i] >> (bit + 1) & 1) != 0) {
				where[bit] = where[bit] + base;
			}
		}
		where += 63;
	}
}
