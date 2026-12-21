// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Fiber switch for x86-64 System V hosts (LLD-02.8 §4.1). Saves the callee-saved registers,
// MXCSR and the x87 control word of the running context on its stack, stores its stack
// pointer, and loads the other's. The frame layout is the one Fiber::start builds.

    .text

// void kaos_fiber_switch(void** save_sp, void* load_sp)
    .globl  kaos_fiber_switch
    .type   kaos_fiber_switch, @function
    .p2align 4
kaos_fiber_switch:
    .cfi_startproc
    pushq   %rbp
    pushq   %rbx
    pushq   %r12
    pushq   %r13
    pushq   %r14
    pushq   %r15
    subq    $8, %rsp
    stmxcsr (%rsp)
    fnstcw  4(%rsp)
    movq    %rsp, (%rdi)
    movq    %rsi, %rsp
    ldmxcsr (%rsp)
    fldcw   4(%rsp)
    addq    $8, %rsp
    popq    %r15
    popq    %r14
    popq    %r13
    popq    %r12
    popq    %rbx
    popq    %rbp
    ret
    .cfi_endproc
    .size   kaos_fiber_switch, . - kaos_fiber_switch

// The first switch into a fiber "returns" here, with the Fiber* in r12 and the stack 16-aligned.
    .globl  kaos_fiber_trampoline
    .type   kaos_fiber_trampoline, @function
    .p2align 4
kaos_fiber_trampoline:
    .cfi_startproc
    .cfi_undefined rip          // the bottom of a fiber's stack: unwinders stop here
    movq    %r12, %rdi
    call    kaos_fiber_main@PLT
    ud2
    .cfi_endproc
    .size   kaos_fiber_trampoline, . - kaos_fiber_trampoline

    .section .note.GNU-stack, "", @progbits
