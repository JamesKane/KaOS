// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel's ktest runner (LLD-12.6 §3.3, §4.7): walks [__ktest_start, __ktest_end), the
// debug linker script's .kaos_ktest section, and prints the KTEST lines of §3.4.
#include "ktest_kernel.hpp"

#include "console.hpp"
#include "facts/facts.hpp"

#include <kaos/ktest/ktest.hpp>

namespace kaos::crucible {

KtestEnv g_ktest_env;

#if KAOS_DEBUG

extern "C" const kaos::ktest::Case __ktest_start[];
extern "C" const kaos::ktest::Case __ktest_end[];

namespace {

// `*` any run, `?` one character; nothing else is special.
bool glob(const char* g, const char* s)
{
	if (*g == '\0') {
		return *s == '\0';
	}
	if (*g == '*') {
		return glob(g + 1, s) || (*s != '\0' && glob(g, s + 1));
	}
	return *s != '\0' && (*g == '?' || *g == *s) && glob(g + 1, s + 1);
}

// The value of `key` (which ends in `=`) among the command line's words, copied into `out`;
// false if the key is absent.
bool option(const boot::BootFacts& f, const char* key, char* out, u32 cap)
{
	u32 klen = 0;
	while (key[klen] != '\0') {
		klen++;
	}
	for (u32 i = 0; i + klen <= f.cmdline_len; i++) {
		if ((i != 0 && f.cmdline[i - 1] != ' ') ||
		    __builtin_memcmp(f.cmdline + i, key, klen) != 0) {
			continue;
		}
		u32 n = 0;
		for (u32 j = i + klen; j < f.cmdline_len && f.cmdline[j] != ' ' && n + 1 < cap; j++) {
			out[n++] = f.cmdline[j];
		}
		out[n] = '\0';
		return true;
	}
	return false;
}

inline u64 rdtime()
{
	u64 t = 0;
	asm volatile("rdtime %0" : "=r"(t));
	return t;
}

u64 ticks_to_ns(u64 ticks, u64 hz)
{
	if (hz == 0) {
		return 0;
	}
	return ticks / hz * 1'000'000'000 + ticks % hz * 1'000'000'000 / hz;
}

} // namespace

void ktest_run(const boot::BootFacts& f, const BootMemory& bm)
{
	char suite[64] = "*";
	(void)option(f, "kaos.test.suite=", suite, sizeof(suite));
	char inject[4] = "";
	g_ktest_env = {&f, &bm,
	               option(f, "kaos.test.inject_failure=", inject, sizeof(inject)) &&
	                   inject[0] == '1'};

	u32 pass = 0, fail = 0, skip = 0;
	for (const kaos::ktest::Case* c = __ktest_start; c < __ktest_end; ++c) {
		if (!glob(suite, c->suite)) {
			continue;
		}
		kaos::ktest::Context ctx;
		const u64 t0 = rdtime();
		c->fn(ctx);
		const u64 ns = ticks_to_ns(rdtime() - t0, f.timebase_hz);
		if (ctx.failed()) {
			++fail;
			if (ctx.failures() > 1) {
				console::printf("KTEST %s/%s FAIL %s:%d %s (+%u more)\n", c->suite, c->name,
				                ctx.file(), ctx.line(), ctx.text(), ctx.failures() - 1);
			} else {
				console::printf("KTEST %s/%s FAIL %s:%d %s\n", c->suite, c->name, ctx.file(),
				                ctx.line(), ctx.text());
			}
		} else if (ctx.skipped() != nullptr) {
			++skip;
			console::printf("KTEST %s/%s SKIP %s\n", c->suite, c->name, ctx.skipped());
		} else {
			++pass;
			console::printf("KTEST %s/%s PASS %llu\n", c->suite, c->name,
			                static_cast<unsigned long long>(ns));
		}
	}
	console::printf("KTEST-END kernel pass=%u fail=%u skip=%u\n", pass, fail, skip);
}

#endif

} // namespace kaos::crucible
