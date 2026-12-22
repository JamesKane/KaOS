/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* The memory self-test's user addresses and calls (uvm.S, vm_selftest.cpp). */
#pragma once
#define UVM_CODE 0x10000 /* 1 page, R X */
#define UVM_A 0x200000   /* 4 pages: one object, then the other */
#define UVM_B 0x400000   /* 4 pages */
#define UVM_C 0x600000   /* 8 pages that come and go under a call's buffer */
#define UVM_D 0x800000   /* 1 page of code */
#define UVM_E 0x40000000 /* the storm's */
#define UVM_E_PAGES 1024
#define UVM_DONE 0x7201 /* a0 which program, a1 what went wrong, a2 and a3 its counts */
#define UVM_REMAP 0
#define UVM_COPY 1
#define UVM_TOGGLE 2
#define UVM_EXEC 3
#define UVM_STORM 4 /* two threads */
