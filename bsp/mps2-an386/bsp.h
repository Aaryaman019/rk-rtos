#ifndef BSP_H
#define BSP_H
#include <stdint.h>
void bsp_init(void);
void bsp_printf(const char *fmt, ...);          /* %s %c %d %u %x */
void bsp_exit(int code) __attribute__((noreturn));
/* Periodic interrupt from TIMER0 (IRQ 8), used as an external event source. */
void bsp_timer_start(uint32_t period_cycles, uint8_t irq_prio, void (*isr)(void));
void bsp_timer_stop(void);
#endif
