/* Compile-time configuration. Override any value with -D. */
#ifndef RK_CONFIG_H
#define RK_CONFIG_H

#ifndef RK_CPU_HZ
#define RK_CPU_HZ        25000000u   /* MPS2-AN386 core clock */
#endif
#ifndef RK_TICK_HZ
#define RK_TICK_HZ       1000u
#endif
#ifndef RK_TIMESLICE
#define RK_TIMESLICE     5u          /* ticks per round-robin slice */
#endif
#ifndef RK_TICKLESS
#define RK_TICKLESS      1
#endif
#ifndef RK_WFI_POLL
#define RK_WFI_POLL      0           /* 1: replace WFI by polling, see port.c */
#endif
#ifndef RK_INITIAL_TICK
#define RK_INITIAL_TICK  0u          /* tests start just below 2^32 */
#endif
#ifndef RK_TRACE_EVENTS
#define RK_TRACE_EVENTS  0u          /* trace buffer length, 0 = compiled out */
#endif

/* Interrupts with a priority value numerically below this are never masked by
 * the kernel, and therefore must never call it. */
#define RK_KERNEL_IRQ_PRIO  0x20u
#define RK_LOWEST_IRQ_PRIO  0xF0u    /* PendSV and SysTick */

#define RK_NUM_PRIO      32u         /* one bit each in a 32-bit bitmap */
#define RK_GUARD_BYTES   32u         /* smallest ARMv7-M MPU region */

#endif
