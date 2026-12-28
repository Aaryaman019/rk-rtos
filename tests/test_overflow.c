/* Recurses until the stack is gone. The MPU guard must stop the task before it
 * writes to the memory below its stack; tests/run.py checks the report. */
#include "bsp.h"
#include "rk.h"

static rk_task_t t;
RK_STACK(stack, 512);

static int recurse(volatile int n)
{
    volatile int pad[4] = { n, n, n, n };
    return recurse(n + 1) + pad[n & 3];
}
static void victim(void *arg) { (void)arg; recurse(0); }

int main(void)
{
    bsp_init();
    rk_init();
    rk_task_create(&t, "victim", victim, NULL, 5, stack, sizeof stack);
    rk_start();
}
