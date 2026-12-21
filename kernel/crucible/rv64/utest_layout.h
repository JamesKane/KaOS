/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* The trap self-test's user addresses (utest.S, trap_selftest.cpp). */
#pragma once
#define UTEST_CODE 0x10000      /* 2 pages, R X */
#define UTEST_CODE_PAGES 2
#define UTEST_DATA 0x12000      /* 2 pages, R W: the dumps */
#define UTEST_DATA_PAGES 2
#define UTEST_STACK_A 0x15000   /* each one page, R W; the value is the top */
#define UTEST_STACK_B 0x16000
#define UTEST_STACK_C 0x17000
#define UTEST_MAPPED_END 0x17000
#define UTEST_UNMAPPED 0x17000
