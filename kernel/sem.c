/* Counting semaphore. A give with a waiter present wakes it without touching
 * count, so a woken task never has to retry. */
#include "internal.h"

void rk_sem_init(rk_sem_t *s, uint32_t initial, uint32_t max)
{
    RK_ASSERT(max > 0 && initial <= max);
    s->count = initial;
    s->max = max;
    list_init(&s->waiters);
}

int rk_sem_take(rk_sem_t *s, uint32_t timeout)
{
    uint32_t key = port_enter();
    int r = RK_OK;
    if (s->count) {
        s->count--;
    } else if (timeout == RK_NO_WAIT) {
        r = RK_ETIMEOUT;
    } else {
        rk_task_t *self = rk_current;
        rk_block(&s->waiters, timeout);
        port_exit(key);
        return self->result;
    }
    port_exit(key);
    return r;
}

int rk_sem_give(rk_sem_t *s)
{
    uint32_t key = port_enter();
    int r = RK_OK;
    if (!list_empty(&s->waiters)) {
        rk_wake(list_first_task(&s->waiters), RK_OK);
        rk_resched();
    } else if (s->count < s->max) {
        s->count++;
    } else {
        r = RK_EOVERFLOW;
    }
    port_exit(key);
    return r;
}
