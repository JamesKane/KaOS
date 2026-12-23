// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A first program that ends, with a child that is still running (LLD-03.2 §4.1, `init.ended`).
#include "p1.hpp"

using namespace p1;

const char* const p1::kProgram = "ended";

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64)
{
	g_start = start;
	g_support = support;
	check(call(KAOS_SYS_DOMAIN_CREATE, 0).status == KAOS_OK, "domain_create");
	Line() << "ended: selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	(void)call(KAOS_SYS_THREAD_EXIT, 7);
	__builtin_trap();
}
