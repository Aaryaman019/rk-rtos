/* Priority inversion, without and then with priority inheritance.
 *
 *   low  (prio 2) takes a mutex at t=0 and needs it for 10 ms of CPU time
 *   high (prio 8) wants the same mutex at t=2 ms
 *   mid  (prio 5) wakes at t=3 ms and burns 40 ms of CPU, using no mutex
 *
 * Without inheritance mid starves low, so high waits for mid as well. */
#include "bsp.h"
#include "rk.h"

static rk_mutex_t mtx;
static rk_task_t control, low, mid, high;
RK_STACK(s_control, 1024);
RK_STACK(s_low, 512);
RK_STACK(s_mid, 512);
RK_STACK(s_high, 512);
static rk_sem_t done;
static uint32_t high_waited;
static uint32_t loops_per_ms;

static void spin(uint32_t n)
{
    __asm volatile("1: subs %0, #1 \n bne 1b" : "+l"(n) : : "cc");
}
static void burn_ms(uint32_t ms) { spin(ms * loops_per_ms); }   /* CPU time */

static void low_main(void *a)
{
    (void)a;
    rk_mutex_lock(&mtx, RK_FOREVER);
    burn_ms(10);
    rk_mutex_unlock(&mtx);
    rk_sem_give(&done);
}
static void mid_main(void *a)
{
    (void)a;
    rk_delay(RK_MS(3));
    burn_ms(40);
    rk_sem_give(&done);
}
static void high_main(void *a)
{
    (void)a;
    rk_delay(RK_MS(2));
    uint32_t t0 = rk_timestamp();
    rk_mutex_lock(&mtx, RK_FOREVER);
    high_waited = rk_timestamp() - t0;
    rk_mutex_unlock(&mtx);
    rk_sem_give(&done);
}

static void run(const char *title)
{
    bsp_printf("\n== %s ==\n", title);
    rk_sem_init(&done, 0, 3);
    rk_delay(1);                     /* align to a tick */
    rk_trace_reset();
    rk_task_create(&low,  "low",  low_main,  NULL, 2, s_low,  sizeof s_low);
    rk_task_create(&mid,  "mid",  mid_main,  NULL, 5, s_mid,  sizeof s_mid);
    rk_task_create(&high, "high", high_main, NULL, 8, s_high, sizeof s_high);
    for (int i = 0; i < 3; i++)
        rk_sem_take(&done, RK_FOREVER);
    rk_trace_dump(bsp_printf);
    bsp_printf("high waited %u us for the mutex\n", high_waited / (RK_CPU_HZ / 1000000u));
    rk_delay(1);
}

static void control_main(void *a)
{
    (void)a;
    uint32_t t0 = rk_timestamp();
    spin(100000);
    loops_per_ms = (uint32_t)(100000ull * (RK_CPU_HZ / 1000u) / (rk_timestamp() - t0));

    rk_mutex_init_no_inherit(&mtx);
    run("without priority inheritance");
    rk_mutex_init(&mtx);
    run("with priority inheritance");
    bsp_exit(0);
}

int main(void)
{
    bsp_init();
    rk_init();
    rk_task_create(&control, "control", control_main, NULL, 10, s_control, sizeof s_control);
    rk_start();
}
