/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* The call self-test's user addresses and calls (ucalls.S, calls_selftest.cpp). */
#pragma once
#define UCALLS_CODE 0x10000 /* 1 page, R X */
#define UCALLS_DATA 0x20000 /* 1 page, R W: the registers, then the cases' buffers */
/* In UCALLS_DATA: x0-x31 and f0-f31 to load before a call, and as the call left them. */
#define UCALLS_IN 0
#define UCALLS_OUT 512
#define UCALLS_BUFFERS 1024
#define UCALLS_NEXT 0x7101
#define UCALLS_READ 0x7102
