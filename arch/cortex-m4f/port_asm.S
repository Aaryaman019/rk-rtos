/* Context switch for ARMv7E-M with FPU.
 *
 * Saved context on the task stack, low to high address:
 *   r4-r11, EXC_RETURN          pushed here
 *   s16-s31                     pushed here, only if the task used the FPU
 *   r0-r3, r12, lr, pc, xPSR    pushed by hardware on exception entry
 *   s0-s15, FPSCR, reserved     reserved by hardware, only if the FPU was used
 *
 * EXC_RETURN bit 4 is 0 when the frame has FPU space. It is saved per task so
 * that the exception return pops the same frame type that was pushed.
 */
#include "rk_config.h"

    .syntax unified
    .cpu cortex-m4
    .fpu fpv4-sp-d16
    .thumb

    .equ MPU_RBAR, 0xE000ED9C

/* Restores the context of rk_current and returns to it. */
.macro RESTORE_CONTEXT
    ldr     r3, =rk_current
    ldr     r2, [r3]
    ldr     r0, [r2, #0]            /* t->sp */
    ldr     r1, [r2, #4]            /* t->guard_rbar */
    ldr     r3, =MPU_RBAR
    str     r1, [r3]                /* move the guard under this stack */
    dsb
    ldmia   r0!, {r4-r11, lr}
    tst     lr, #0x10
    it      eq
    vldmiaeq r0!, {s16-s31}
    msr     psp, r0
    isb
    bx      lr
.endm

    .global PendSV_Handler
    .type   PendSV_Handler, %function
PendSV_Handler:
    mrs     r0, psp
    tst     lr, #0x10
    it      eq
    vstmdbeq r0!, {s16-s31}         /* also triggers the lazy save of s0-s15 */
    stmdb   r0!, {r4-r11, lr}
    ldr     r3, =rk_current
    ldr     r2, [r3]
    str     r0, [r2, #0]

    movs    r0, #RK_KERNEL_IRQ_PRIO
    msr     basepri, r0
    dsb
    isb
    bl      rk_switch_context       /* updates rk_current; lr already saved */
    movs    r0, #0
    msr     basepri, r0
    RESTORE_CONTEXT
    .size   PendSV_Handler, . - PendSV_Handler

/* Used once, by port_start, to enter the first task. */
    .global SVC_Handler
    .type   SVC_Handler, %function
SVC_Handler:
    movs    r0, #0
    msr     basepri, r0
    RESTORE_CONTEXT
    .size   SVC_Handler, . - SVC_Handler

    .global port_start_first
    .type   port_start_first, %function
port_start_first:
    ldr     r0, =0xE000ED08         /* VTOR: word 0 is the initial MSP */
    ldr     r0, [r0]
    ldr     r0, [r0]
    msr     msp, r0                 /* discard main()'s stack */
    movs    r0, #0
    msr     control, r0             /* clear FPCA: no FPU state to keep */
    isb
    svc     0
    b       .
    .size   port_start_first, . - port_start_first

/* r0 = EXC_RETURN, so that C can report where the fault came from. */
    .global MemManage_Handler
    .global HardFault_Handler
    .global BusFault_Handler
    .global UsageFault_Handler
    .thumb_func
MemManage_Handler:
    .thumb_func
HardFault_Handler:
    .thumb_func
BusFault_Handler:
    .thumb_func
UsageFault_Handler:
    mrs     r0, psp
    b       port_fault
