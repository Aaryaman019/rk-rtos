/* Cortex-M4F port interface used by the kernel. */
#ifndef RK_PORT_H
#define RK_PORT_H

#include <stdint.h>
#include "rk.h"

#define SCB_ICSR            (*(volatile uint32_t *)0xE000ED04u)
#define ICSR_PENDSVSET      (1u << 28)
#define ICSR_PENDSTSET      (1u << 26)

/* Critical section: raise BASEPRI and return the old value. basepri_max only
 * ever raises the masking level, so sections nest safely. */
static inline uint32_t port_enter(void)
{
    uint32_t key;
    __asm volatile("mrs %0, basepri   \n"
                   "msr basepri_max, %1 \n"
                   "dsb \n isb"
                   : "=&r"(key) : "r"(RK_KERNEL_IRQ_PRIO) : "memory");
    return key;
}

/* The ISB guarantees that a pended PendSV is taken before the next
 * instruction, which is what makes a blocking call actually block. */
static inline void port_exit(uint32_t key)
{
    __asm volatile("msr basepri, %0 \n dsb \n isb" : : "r"(key) : "memory");
}

static inline int port_in_isr(void)
{
    uint32_t ipsr;
    __asm volatile("mrs %0, ipsr" : "=r"(ipsr));
    return ipsr != 0;
}

static inline void port_pend_switch(void) { SCB_ICSR = ICSR_PENDSVSET; }

void port_init_context(rk_task_t *t, void (*fn)(void *), void *arg);
void port_start(void) __attribute__((noreturn));
void port_idle(void);

#endif
