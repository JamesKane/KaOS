/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * What FreeBSD's tests take from ATF (LLD-10.1 §8), over suite.cpp: a file is a list of cases, and
 * the driver runs each in a process of its own.
 */
#ifndef KAOS_SUITE_ATF_C_H
#define KAOS_SUITE_ATF_C_H

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct atf_tc {
	const char* name;
	void (*head)(struct atf_tc*);
	void (*body)(const struct atf_tc*);
} atf_tc_t;
typedef struct atf_tp {
	void* files; /* the driver's */
} atf_tp_t;
typedef int atf_error_t;

static inline atf_error_t atf_no_error(void)
{
	return 0;
}

struct suite_file {
	const char* name;
	atf_error_t (*add)(atf_tp_t*);
	struct suite_file* next;
};
void suite_register(struct suite_file*);
void suite_add(atf_tp_t*, atf_tc_t*);

/* `fatal`: the case ends here. */
void suite_failed(const char* file, int line, bool fatal, const char* format, ...)
    __attribute__((format(printf, 4, 5)));
void atf_tc_fail(const char*, ...) __attribute__((format(printf, 1, 2), noreturn));
void atf_tc_fail_nonfatal(const char*, ...) __attribute__((format(printf, 1, 2)));
void atf_tc_fail_check(const char* file, size_t line, const char*, ...)
    __attribute__((format(printf, 3, 4)));
void atf_tc_skip(const char*, ...) __attribute__((format(printf, 1, 2), noreturn));
void atf_tc_pass(void) __attribute__((noreturn));
void atf_tc_expect_pass(void);
void atf_tc_expect_fail(const char*, ...) __attribute__((format(printf, 1, 2)));
void atf_tc_expect_death(const char*, ...) __attribute__((format(printf, 1, 2)));
void atf_tc_expect_signal(int, const char*, ...) __attribute__((format(printf, 2, 3)));
void atf_tc_set_md_var(atf_tc_t*, const char* name, const char* value, ...)
    __attribute__((format(printf, 3, 4)));
const char* atf_tc_get_config_var(const atf_tc_t*, const char* name);
bool atf_utils_create_file(const char* path, const char* format, ...)
    __attribute__((format(printf, 2, 3)));

#define ATF_TC_WITHOUT_HEAD(tc)                                                                    \
	static void suite_body_##tc(const atf_tc_t*);                                                  \
	static atf_tc_t suite_tc_##tc = {#tc, NULL, suite_body_##tc}
#define ATF_TC(tc)                                                                                 \
	static void suite_head_##tc(atf_tc_t*);                                                        \
	static void suite_body_##tc(const atf_tc_t*);                                                  \
	static atf_tc_t suite_tc_##tc = {#tc, suite_head_##tc, suite_body_##tc}
/* Each case has a new directory, so there is nothing to clean. */
#define ATF_TC_WITH_CLEANUP(tc)                                                                    \
	static void suite_cleanup_##tc(const atf_tc_t*) __attribute__((unused));                       \
	ATF_TC(tc)
#define ATF_TC_HEAD(tc, arg) static void suite_head_##tc(atf_tc_t* arg __attribute__((unused)))
#define ATF_TC_BODY(tc, arg)                                                                       \
	static void suite_body_##tc(const atf_tc_t* arg __attribute__((unused)))
#define ATF_TC_CLEANUP(tc, arg)                                                                    \
	static void suite_cleanup_##tc(const atf_tc_t* arg __attribute__((unused)))
#define ATF_TP_ADD_TC(tp, tc) suite_add(tp, &suite_tc_##tc)
#define ATF_TP_ADD_TCS(tp)                                                                         \
	static atf_error_t suite_cases(atf_tp_t*);                                                     \
	__attribute__((constructor)) static void suite_begin(void)                                     \
	{                                                                                              \
		static struct suite_file file = {SUITE_FILE, suite_cases, NULL};                           \
		suite_register(&file);                                                                     \
	}                                                                                              \
	static atf_error_t suite_cases(atf_tp_t* tp)

#define SUITE_IF(fatal, bad, ...)                                                                  \
	do {                                                                                           \
		if (bad) {                                                                                 \
			suite_failed(SUITE_FILE, __LINE__, fatal, __VA_ARGS__);                                \
		}                                                                                          \
	} while (0)
#define SUITE_TEXT(fatal, a, b, ...)                                                               \
	do {                                                                                           \
		const char *suite_a = (a), *suite_b = (b);                                                 \
		if (strcmp(suite_a, suite_b) != 0) {                                                       \
			suite_failed(SUITE_FILE, __LINE__, fatal, "%s != %s (%s != %s)", #a, #b, suite_a,      \
			             suite_b);                                                                 \
			SUITE_IF(fatal, true, __VA_ARGS__);                                                    \
		}                                                                                          \
	} while (0)
#define SUITE_ERRNO(fatal, error, x)                                                               \
	do {                                                                                           \
		const bool suite_is = (x);                                                                 \
		const int suite_e = errno;                                                                 \
		SUITE_IF(fatal, !suite_is, "%s is not so (%s)", #x, strerror(suite_e));                    \
		SUITE_IF(fatal, suite_e != (error), "%s: %s and not %s", #x, strerror(suite_e), #error);   \
	} while (0)

#define ATF_REQUIRE(x) SUITE_IF(true, !(x), "%s", #x)
#define ATF_CHECK(x) SUITE_IF(false, !(x), "%s", #x)
#define ATF_REQUIRE_MSG(x, ...) SUITE_IF(true, !(x), __VA_ARGS__)
#define ATF_CHECK_MSG(x, ...) SUITE_IF(false, !(x), __VA_ARGS__)
#define ATF_REQUIRE_EQ(a, b) SUITE_IF(true, (a) != (b), "%s != %s", #a, #b)
#define ATF_CHECK_EQ(a, b) SUITE_IF(false, (a) != (b), "%s != %s", #a, #b)
#define ATF_REQUIRE_EQ_MSG(a, b, ...) SUITE_IF(true, (a) != (b), __VA_ARGS__)
#define ATF_CHECK_EQ_MSG(a, b, ...) SUITE_IF(false, (a) != (b), __VA_ARGS__)
#define SUITE_INTEQ(fatal, a, b)                                                                   \
	SUITE_IF(fatal, (a) != (b), "%s != %s (%jd != %jd)", #a, #b, (intmax_t)(a), (intmax_t)(b))
#define ATF_REQUIRE_INTEQ(a, b) SUITE_INTEQ(true, a, b)
#define ATF_CHECK_INTEQ(a, b) SUITE_INTEQ(false, a, b)
#define ATF_REQUIRE_INTEQ_MSG(a, b, ...) SUITE_IF(true, (a) != (b), __VA_ARGS__)
#define ATF_REQUIRE_STREQ(a, b) SUITE_TEXT(true, a, b, "strings differ")
#define ATF_CHECK_STREQ(a, b) SUITE_TEXT(false, a, b, "strings differ")
#define ATF_REQUIRE_STREQ_MSG(a, b, ...) SUITE_TEXT(true, a, b, __VA_ARGS__)
#define ATF_CHECK_STREQ_MSG(a, b, ...) SUITE_TEXT(false, a, b, __VA_ARGS__)
#define ATF_CHECK_WCSEQ(a, b) SUITE_IF(false, wcscmp(a, b) != 0, "%s != %s", #a, #b)
#define ATF_REQUIRE_WCSEQ(a, b) SUITE_IF(true, wcscmp(a, b) != 0, "%s != %s", #a, #b)
#define ATF_REQUIRE_ERRNO(e, x) SUITE_ERRNO(true, e, x)
#define ATF_CHECK_ERRNO(e, x) SUITE_ERRNO(false, e, x)

#ifdef __cplusplus
}
#endif

#endif /* KAOS_SUITE_ATF_C_H */
