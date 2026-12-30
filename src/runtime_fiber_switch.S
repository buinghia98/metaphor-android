/* SPDX-License-Identifier: GPL-2.0-or-later
 * Host stack switch for fibers (src/runtime_fiber.c), AArch64, ELF and Mach-O.
 *
 * void bbfiber_switch(void **save_sp, void *restore_sp)
 * Pushes what AAPCS64 says a callee keeps (x19-x29, x30, d8-d15) and FPCR, stores sp at *save_sp, takes restore_sp and pops the same.
 * x18 is not touched: it belongs to the host thread (Android's shadow call stack, Apple's platform register).
 * Frame, 176 bytes from sp: x19..x28 at 0..79, x29 x30 at 80, d8..d15 at 96..159, FPCR at 160. */
#if defined(__aarch64__)
#if defined(__APPLE__)
#define SYMBOL(name) _##name
#else
#define SYMBOL(name) name
#endif
    .text
    .globl SYMBOL(bbfiber_switch)
    .p2align 4
SYMBOL(bbfiber_switch):
    .cfi_startproc
    sub sp, sp, #176
    stp x19, x20, [sp, #0]
    stp x21, x22, [sp, #16]
    stp x23, x24, [sp, #32]
    stp x25, x26, [sp, #48]
    stp x27, x28, [sp, #64]
    stp x29, x30, [sp, #80]
    stp d8, d9, [sp, #96]
    stp d10, d11, [sp, #112]
    stp d12, d13, [sp, #128]
    stp d14, d15, [sp, #144]
    mrs x9, fpcr
    str x9, [sp, #160]
    mov x9, sp
    str x9, [x0]
    mov sp, x1
    ldr x9, [sp, #160]
    msr fpcr, x9
    ldp x19, x20, [sp, #0]
    ldp x21, x22, [sp, #16]
    ldp x23, x24, [sp, #32]
    ldp x25, x26, [sp, #48]
    ldp x27, x28, [sp, #64]
    ldp x29, x30, [sp, #80]
    ldp d8, d9, [sp, #96]
    ldp d10, d11, [sp, #112]
    ldp d12, d13, [sp, #128]
    ldp d14, d15, [sp, #144]
    add sp, sp, #176
    ret
    .cfi_endproc

/* The first frame of a new host stack returns here: x19 = argument, x20 = function, which does not return. No caller: unwinders stop. */
    .globl SYMBOL(bbfiber_start)
    .p2align 4
SYMBOL(bbfiber_start):
    .cfi_startproc
    .cfi_undefined x30
    mov x0, x19
    blr x20
    brk #1
    .cfi_endproc
#endif
#if defined(__ELF__)
    .section .note.GNU-stack,"",%progbits
#endif
