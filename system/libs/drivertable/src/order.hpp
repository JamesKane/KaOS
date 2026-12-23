// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The order of the strings in the table's matches: by bytes, a shorter one first.
#pragma once

#include <kstd/str_view.hpp>

namespace kaos::drivertable {

inline int compare(kstd::StrView a, kstd::StrView b)
{
	for (size_t i = 0; i < a.size() && i < b.size(); i++) {
		if (a[i] != b[i]) {
			return static_cast<unsigned char>(a[i]) < static_cast<unsigned char>(b[i]) ? -1 : 1;
		}
	}
	return a.size() == b.size() ? 0 : a.size() < b.size() ? -1 : 1;
}

} // namespace kaos::drivertable
