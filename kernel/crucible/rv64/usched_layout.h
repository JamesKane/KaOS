/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* The scheduler self-test's user address and calls (usched.S, sched_selftest.cpp). */
#pragma once
#define USCHED_CODE 0x10000 /* 1 page, R X; the program uses no stack */
#define USCHED_HOP 0x7001
#define USCHED_STALE 0x7002
#define USCHED_WAIT 0x7003
#define USCHED_CONTROL 0x7004
