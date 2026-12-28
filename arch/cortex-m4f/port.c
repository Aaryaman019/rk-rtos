/* Cortex-M4F port: initial context, SysTick, tickless idle, MPU guard, faults. */
#include "../../kernel/internal.h"

#define REG(a)        (*(volatile uint32_t *)(a))
#define SYST_CSR      REG(0xE000E010u)
#define SYST_RVR      REG(0xE000E014u)
#define SYST_CVR      REG(0xE000E018u)
#define SCB_SHPR2     REG(0xE000ED1Cu)   /* SVCall in bits 31:24 */
#define SCB_SHPR3     REG(0xE000ED20u)   /* SysTick 31:24, PendSV 23:16 */
#define SCB_SHCSR     REG(0xE000ED24u)
#define SCB_CFSR      REG(0xE000ED28u)
#define SCB_MMFAR     REG(0xE000ED34u)
#define MPU_CTRL      REG(0xE000ED94u)
#define MPU_RNR       REG(0xE000ED98u)
#define MPU_RBAR      REG(0xE000ED9Cu)
#define MPU_RASR      REG(0xE000EDA0u)

#define CSR_ENABLE    (1u << 0)
#define CSR_TICKINT   (1u << 1)
#define CSR_CLKSOURCE (1u << 2)
#define CSR_STOPPED   (CSR_CLKSOURCE | CSR_TICKINT)
#define CSR_RUNNING   (CSR_STOPPED | CSR_ENABLE)

#define CYCLES_PER_TICK (RK_CPU_HZ / RK_TICK_HZ)
#define MAX_SLEEP_TICKS (0x00FFFFFFu / CYCLES_PER_TICK)   /* 24-bit counter */

#define GUARD_REGION  7u                 /* highest region number wins */

static uint32_t next_edge;               /* timestamp of the next tick */

void port_start_first(void) __attribute__((noreturn));

/* Builds the frame that PendSV would have saved, so that starting a task is the
 * same operation as resuming one. */
void port_init_context(rk_task_t *t, void (*fn)(void *), void *arg)
{
    uint32_t *sp = (uint32_t *)(void *)(t->stack + t->stack_size);
    *--sp = 0x01000000u;                 /* xPSR: Thumb bit */
    *--sp = (uint32_t)fn & ~1u;          /* pc */
    *--sp = (uint32_t)rk_task_exit;      /* lr: returning from fn exits */
    sp -= 4;                             /* r12, r3, r2, r1 */
    *--sp = (uint32_t)arg;               /* r0 */
    *--sp = 0xFFFFFFFDu;                 /* EXC_RETURN: thread, PSP, no FPU */
    sp -= 8;                             /* r11-r4 */
    t->sp = sp;
    t->guard_rbar = (uint32_t)t->stack | (1u << 4) | GUARD_REGION;  /* VALID */
}

void port_start(void)
{
    SCB_SHPR2 = 0;                       /* SVC must run above BASEPRI */
    SCB_SHPR3 = (RK_LOWEST_IRQ_PRIO << 24) | (RK_LOWEST_IRQ_PRIO << 16);
    SCB_SHCSR |= 7u << 16;               /* MemManage, BusFault, UsageFault */

    MPU_RNR  = GUARD_REGION;
    MPU_RBAR = rk_current->guard_rbar;
    MPU_RASR = (1u << 28) | (4u << 1) | 1u;  /* XN, no access, 32 B, enable */
    MPU_CTRL = (1u << 2) | 1u;           /* default map elsewhere, enable */
    __asm volatile("dsb \n isb");

    next_edge = rk_timestamp() + CYCLES_PER_TICK;
    SYST_RVR = CYCLES_PER_TICK - 1u;
    SYST_CVR = 0;
    SYST_CSR = CSR_RUNNING;
    port_start_first();
}

/* QEMU's virtual clock is not exact across WFI: with -icount sleep=off a tick
 * takes twice as long, with sleep=on it depends on host scheduling. Polling
 * for a pending exception has the same meaning (VECTPENDING, like WFI, ignores
 * PRIMASK) but only executes instructions, so drift can be measured exactly. */
static void wait_for_interrupt(void)
{
#if RK_WFI_POLL
    while (((SCB_ICSR >> 12) & 0x1FFu) == 0) { }
#else
    __asm volatile("dsb \n wfi \n isb" : : : "memory");
#endif
}

void SysTick_Handler(void)
{
    next_edge += CYCLES_PER_TICK;
    rk_tick_advance(1);
}

#if RK_TICKLESS
/* Programs SysTick to fire at timestamp `edge`, then once per tick.
 *
 * Stopping and restarting SysTick loses the cycles in between. Computing each
 * restart from an absolute timestamp, instead of from the old counter value,
 * keeps those losses from accumulating. */
static void systick_run_until(uint32_t edge)
{
    int32_t first = (int32_t)(edge - rk_timestamp());
    if (first < 2)
        first = 2;                       /* late; and RVR = 0 would stop it */
    SYST_RVR = (uint32_t)first - 1u;
    SYST_CVR = 0;
    SYST_CSR = CSR_RUNNING;
    while (SYST_CVR == 0) { }            /* wait until RVR has been loaded */
    SYST_RVR = CYCLES_PER_TICK - 1u;
}

/* Sleeps until the next timeout with a single SysTick period.
 *
 * PRIMASK is set throughout: WFI still wakes on a pending interrupt, but the
 * handler runs only after the tick count has been corrected. */
void port_idle(void)
{
    __asm volatile("cpsid i" : : : "memory");
    uint32_t n = rk_idle_ticks();
    if (n > MAX_SLEEP_TICKS)
        n = MAX_SLEEP_TICKS;

    if (n == 1) {
        wait_for_interrupt();
    } else if (n >= 2 && !(SCB_ICSR & ICSR_PENDSTSET)) {
        uint32_t target = next_edge + (n - 1u) * CYCLES_PER_TICK;
        SYST_CSR = CSR_STOPPED;
        if (SCB_ICSR & ICSR_PENDSTSET) { /* an edge passed just before the stop */
            systick_run_until(next_edge + CYCLES_PER_TICK);
        } else {
            systick_run_until(target);
            wait_for_interrupt();
            SYST_CSR = CSR_STOPPED;
            if (SCB_ICSR & ICSR_PENDSTSET) {
                /* Slept to the end. The pending SysTick counts the last tick. */
                rk_ticks_skip(n - 1u);
                next_edge = target;
                systick_run_until(target + CYCLES_PER_TICK);
            } else {
                /* Another interrupt woke us before the target edge. */
                int32_t left = (int32_t)(target - rk_timestamp());
                uint32_t edges = left <= 0 ? 1u :
                    ((uint32_t)left + CYCLES_PER_TICK - 1u) / CYCLES_PER_TICK;
                if (edges > n)
                    edges = n;
                rk_ticks_skip(n - edges);
                next_edge = target - (edges - 1u) * CYCLES_PER_TICK;
                systick_run_until(next_edge);
            }
        }
    }
    __asm volatile("cpsie i \n isb" : : : "memory");
}
#else
void port_idle(void) { wait_for_interrupt(); }
#endif

/* Entered from the fault vectors on the main stack, so this works even when the
 * task stack is exhausted. */
void port_fault(uint32_t psp) __attribute__((noreturn, used));
void port_fault(uint32_t psp)
{
    uint32_t cfsr = SCB_CFSR, mmfar = SCB_MMFAR;
    const rk_task_t *t = rk_current;
    const char *what = "fault";
    if (t) {
        uint32_t base = (uint32_t)t->stack;
        int hit_guard = (cfsr & (1u << 7)) && mmfar - base < RK_GUARD_BYTES;
        int stacking  = (cfsr & (1u << 4)) != 0;     /* MSTKERR */
        if (hit_guard || stacking)
            what = "stack overflow";
    }
    rk_panic(what, t ? t->name : "-", cfsr, psp);
}
