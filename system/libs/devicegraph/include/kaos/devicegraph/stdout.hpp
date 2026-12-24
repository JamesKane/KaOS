// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The devicetree's console (LLD-05.4 §4.5): for the device_manager, which gives the log to its
// part, and for the driver, which has other ports in the same page.
#pragma once

#include <kaos/fdt/fdt.hpp>

namespace kaos::devicegraph {

// The node of /chosen/stdout-path, its options cut off, by its path or its alias. False: none, or
// the command line has kaos.console=none.
inline bool stdout_node(const fdt::Blob& tree, uint32_t& node)
{
	uint32_t at = 0;
	fdt::Prop p;
	kstd::StrView path;
	if (tree.by_path("/chosen", at) != fdt::Error::Ok) {
		return false;
	}
	if (kstd::StrView words;
	    tree.prop(at, "bootargs", p) == fdt::Error::Ok && fdt::as_string(p, words)) {
		constexpr kstd::StrView kNone = "kaos.console=none";
		for (size_t i = 0; i + kNone.size() <= words.size(); i++) {
			const size_t end = i + kNone.size();
			if (words.substr(i, kNone.size()) == kNone && (i == 0 || words[i - 1] == ' ') &&
			    (end == words.size() || words[end] == ' ')) {
				return false;
			}
		}
	}
	if (tree.prop(at, "stdout-path", p) != fdt::Error::Ok || !fdt::as_string(p, path)) {
		return false;
	}
	path = path.substr(0, path.find(':'));
	if (!path.starts_with("/")) {
		if (tree.by_path("/aliases", at) != fdt::Error::Ok ||
		    tree.prop(at, path, p) != fdt::Error::Ok || !fdt::as_string(p, path)) {
			return false;
		}
	}
	return tree.by_path(path, node) == fdt::Error::Ok;
}

} // namespace kaos::devicegraph
