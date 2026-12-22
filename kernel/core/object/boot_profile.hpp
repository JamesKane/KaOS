// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The arena overrides of the boot profile (LLD-02.3 §4.15): /chosen/kaos,arena-<kind> (one or
// two cells) first, then the command line's kaos.arena.<kind>=N, which wins.
#pragma once

#include <cstddef>
#include <cstdint>
#include <kaos/fdt/fdt.hpp>
#include <kaos/object/profile.hpp>
#include <kstd/str_view.hpp>

namespace kaos::core::object {

// `bad(StrView)` is called with each word or property that cannot be used.
template <class Bad>
void read_chosen_overrides(const fdt::Blob& b, kaos::object::ProfileInput& in, Bad&& bad)
{
	std::uint32_t chosen;
	if (b.by_path("/chosen", chosen) != fdt::Error::Ok) {
		return;
	}
	for (const kaos::object::KindRule& r : kaos::object::kRules) {
		// "kaos,arena-" and the kind's name.
		constexpr kstd::StrView prefix = "kaos,arena-";
		char name[48];
		std::size_t n = 0;
		for (char c : prefix) {
			name[n++] = c;
		}
		for (const char* p = r.name; *p != '\0' && n < sizeof(name); p++) {
			name[n++] = *p;
		}
		const kstd::StrView key(name, n);
		fdt::Prop p;
		if (b.prop(chosen, key, p) != fdt::Error::Ok) {
			continue;
		}
		if ((p.len != 4 && p.len != 8) || in.n_overrides == kaos::object::kMaxOverrides) {
			bad(key);
			continue;
		}
		const std::uint64_t hi = p.len == 8 ? fdt::be32(p.data) : 0;
		in.overrides[in.n_overrides++] = {r.kind, hi << 32 | fdt::be32(p.data + p.len - 4)};
	}
}

template <class Bad>
void read_cmdline_overrides(kstd::StrView line, kaos::object::ProfileInput& in, Bad&& bad)
{
	std::size_t i = 0;
	while (i < line.size()) {
		std::size_t end = line.find(' ', i);
		if (end == kstd::StrView::npos) {
			end = line.size();
		}
		const kstd::StrView word = line.substr(i, end - i);
		if (word.starts_with("kaos.arena.") && !kaos::object::parse_arena_override(word, in)) {
			bad(word);
		}
		i = end + 1;
	}
}

} // namespace kaos::core::object
