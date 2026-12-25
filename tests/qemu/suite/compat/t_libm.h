/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* For NetBSD's tests of the mathematics: what a function must answer for one argument. */
#pragma once
#include <math.h>
#define T_LIBM_NAN (0.0 / 0.0)
#define T_LIBM_PLUS_INF (1.0 / 0.0)
#define T_LIBM_MINUS_INF (-1.0 / 0.0)

#define KAOS_LIBM_MUST(good, n, fn, arg, got, want)                                                \
	do {                                                                                           \
		if (!(good)) {                                                                             \
			atf_tc_fail_nonfatal("%u: %s(%g) is %.14Lg, not %s", (unsigned)(n), #fn,               \
			                     (double)(arg), (long double)(got), want);                         \
		}                                                                                          \
	} while (0)
/* Within `most` of `want`, relatively; the same infinity is the same. */
#define T_LIBM_CHECK(n, fn, arg, want, most)                                                       \
	do {                                                                                           \
		const long double got_ = fn(arg), want_ = (want);                                          \
		KAOS_LIBM_MUST(got_ == want_ || fabsl((got_ - want_) / want_) <= (most), n, fn, arg, got_, \
		               #want);                                                                     \
	} while (0)
#define T_LIBM_CHECK_NAN(n, fn, arg)                                                               \
	do {                                                                                           \
		const double got_ = fn(arg);                                                               \
		KAOS_LIBM_MUST(isnan(got_), n, fn, arg, got_, "NaN");                                      \
	} while (0)
#define T_LIBM_CHECK_PLUS_ZERO(n, fn, arg)                                                         \
	do {                                                                                           \
		const double got_ = fn(arg);                                                               \
		KAOS_LIBM_MUST(got_ == 0.0 && !signbit(got_), n, fn, arg, got_, "+0");                     \
	} while (0)
#define T_LIBM_CHECK_MINUS_ZERO(n, fn, arg)                                                        \
	do {                                                                                           \
		const double got_ = fn(arg);                                                               \
		KAOS_LIBM_MUST(got_ == 0.0 && signbit(got_), n, fn, arg, got_, "-0");                      \
	} while (0)

#define ATF_LIBM_TEST(name, says)                                                                  \
	ATF_TC(name);                                                                                  \
	ATF_TC_HEAD(name, tc)                                                                          \
	{                                                                                              \
		atf_tc_set_md_var(tc, "descr", says);                                                      \
	}                                                                                              \
	ATF_TC_BODY(name, tc)
