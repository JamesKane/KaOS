// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel's self-tests (LLD-12.6 §4.7): the debug kernel runs its ktest cases at boot, after
// step 13 and before step 14, on core 0, and prints the §3.4 KTEST lines and `KTEST-END kernel`.
// Command line: `kaos.test.suite=<glob>` runs only matching suites (`*` and `?`);
// `kaos.test.inject_failure=1` makes `ktest/inject` fail, the control of selftest.qtest. The
// release kernel has neither the cases nor the runner, and ignores `kaos.test.*`.
#pragma once

#include "kmem.hpp"

namespace kaos::boot {
struct BootFacts;
}

namespace kaos::crucible {

// What the cases see of the boot (set by ktest_run, read only).
struct KtestEnv {
	const boot::BootFacts* facts = nullptr;
	const BootMemory* memory = nullptr;
	bool inject_failure = false;
};
extern KtestEnv g_ktest_env;

// The value of `key` (which ends in `=`) among the command line's words, copied into `out`;
// false if the key is absent, and always in the release kernel.
#if KAOS_DEBUG
bool test_option(const boot::BootFacts& f, const char* key, char* out, u32 cap);
void ktest_run(const boot::BootFacts& f, const BootMemory& bm);
#else
inline bool test_option(const boot::BootFacts&, const char*, char*, u32)
{
	return false;
}
inline void ktest_run(const boot::BootFacts&, const BootMemory&)
{
}
#endif

} // namespace kaos::crucible
