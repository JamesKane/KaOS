// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the H3 tests share: a check that a SysHost has nothing to complain about, and the control
// that a run is.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <kaos/ktest/ktest.hpp>
#include <kaos/syshost/syshost.hpp>
#include <string>
#include <string_view>

namespace kaos::hosttest {

// Null when it is not set.
inline const char* env(const char* name)
{
	return std::getenv(name); // NOLINT(concurrency-mt-unsafe): nothing sets these
}
// Is this the control of that name (kaos_h3_control)?
inline bool flaw(std::string_view name)
{
	const char* f = env("KAOS_H3_FLAW");
	return f != nullptr && name == f;
}
inline bool fine(SysHost& s)
{
	s.end_all();
	const std::string f = s.failures();
	if (!f.empty()) {
		// The programs' lines too: a check that failed in one of them is named only there.
		std::fprintf(stderr, "%s\n%sthe log:\n%s\n", f.c_str(), s.dump().c_str(), s.log().c_str());
	}
	return f.empty();
}

} // namespace kaos::hosttest
