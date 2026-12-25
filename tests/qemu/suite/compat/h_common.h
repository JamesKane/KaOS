/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* For NetBSD's tests of threads: a call that must answer 0, or `want`. */
#pragma once
#include <string.h>
#define PTHREAD_REQUIRE_STATUS(call, want)                                                         \
	do {                                                                                           \
		const int answer_ = (call);                                                                \
		ATF_REQUIRE_MSG(answer_ == (want), "%s: %s", #call, strerror(answer_));                    \
	} while (0)
#define PTHREAD_REQUIRE(call) PTHREAD_REQUIRE_STATUS(call, 0)
