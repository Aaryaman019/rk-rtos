/* Board support: ARM MPS2 with the AN386 image (Cortex-M4F), as in QEMU. */
#include <stdarg.h>
#include "bsp.h"
#include "rk.h"

#define REG(a) (*(volatile uint32_t *)(a))

/* CMSDK APB UART0 */
#define UART_DATA    REG(0x40004000u)
#define UART_STATE   REG(0x40004004u)
#define UART_CTRL    REG(0x40004008u)
#define UART_BAUDDIV REG(0x40004010u)

/* CMSDK APB timers: 32-bit down-counters */
#define T0_CTRL      REG(0x40000000u)
#define T0_VALUE     REG(0x40000004u)
#define T0_RELOAD    REG(0x40000008u)
#define T0_INTCLEAR  REG(0x4000000Cu)
#define T1_CTRL      REG(0x40001000u)
#define T1_VALUE     REG(0x40001004u)
#define T1_RELOAD    REG(0x40001008u)
#define TIMER0_IRQ   8u

#define NVIC_ISER0   REG(0xE000E100u)
#define NVIC_ICER0   REG(0xE000E180u)
#define NVIC_IPR8    (*(volatile uint8_t *)(0xE000E400u + TIMER0_IRQ))

static void (*timer_isr)(void);

void bsp_init(void)
{
    UART_BAUDDIV = 217;              /* 115200 at 25 MHz */
    UART_CTRL = 1;                   /* TX enable */
    T1_RELOAD = 0xFFFFFFFFu;
    T1_VALUE = 0xFFFFFFFFu;
    T1_CTRL = 1;
}

uint32_t rk_timestamp(void) { return ~T1_VALUE; }

void bsp_timer_start(uint32_t period, uint8_t prio, void (*isr)(void))
{
    timer_isr = isr;
    T0_CTRL = 0;
    T0_INTCLEAR = 1;
    T0_RELOAD = period - 1u;
    T0_VALUE = period - 1u;
    NVIC_IPR8 = prio;
    NVIC_ISER0 = 1u << TIMER0_IRQ;
    T0_CTRL = (1u << 3) | 1u;        /* interrupt enable, run */
}

void bsp_timer_stop(void)
{
    T0_CTRL = 0;
    T0_INTCLEAR = 1;
    NVIC_ICER0 = 1u << TIMER0_IRQ;
}

void Timer0_Handler(void)
{
    T0_INTCLEAR = 1;
    timer_isr();
}

static void put(char c)
{
    while (UART_STATE & 1u) { }      /* TX full */
    UART_DATA = (uint32_t)c;
}

static void put_num(uint32_t v, uint32_t base)
{
    char b[10];
    int n = 0;
    do { b[n++] = "0123456789abcdef"[v % base]; v /= base; } while (v);
    while (n) put(b[--n]);
}

void bsp_printf(const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    for (; *f; f++) {
        if (*f != '%') { put(*f); continue; }
        switch (*++f) {
        case 's': for (const char *s = va_arg(ap, const char *); *s; s++) put(*s); break;
        case 'c': put((char)va_arg(ap, int)); break;
        case 'u': put_num(va_arg(ap, uint32_t), 10); break;
        case 'x': put_num(va_arg(ap, uint32_t), 16); break;
        case 'd': {
            int32_t v = va_arg(ap, int32_t);
            if (v < 0) put('-');
            put_num(v < 0 ? 0u - (uint32_t)v : (uint32_t)v, 10);
            break;
        }
        default: put(*f); break;
        }
    }
    va_end(ap);
}

/* Semihosting SYS_EXIT_EXTENDED: ends QEMU with this status. */
void bsp_exit(int code)
{
    uint32_t block[2] = { 0x20026u, (uint32_t)code };
    register uint32_t r0 __asm("r0") = 0x20u;
    register uint32_t *r1 __asm("r1") = block;
    __asm volatile("bkpt 0xAB" : "+r"(r0) : "r"(r1) : "memory");
    for (;;) { }
}

void rk_panic(const char *what, const char *task, uint32_t a, uint32_t b)
{
    __asm volatile("cpsid i");
    bsp_printf("\nPANIC: %s, task=%s cfsr=0x%x psp=0x%x\n", what, task, a, b);
    bsp_exit(2);
}
