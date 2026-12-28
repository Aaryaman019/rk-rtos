/* Mutex with transitive priority inheritance and deadlock detection.
 *
 * Rule: a task's effective priority is the maximum of its base priority and
 * that of the first waiter on every mutex it holds. Rather than patching
 * priorities differently on lock, unlock and timeout, all three call
 * rk_mutex_reprioritize(), which re-evaluates the rule and follows the chain of
 * owners for as long as something changes. */
#include "internal.h"

static void init(rk_mutex_t *m, uint8_t inherit)
{
    m->owner = NULL;
    m->held_next = NULL;
    m->inherit = inherit;
    list_init(&m->waiters);
}
void rk_mutex_init(rk_mutex_t *m) { init(m, 1); }
void rk_mutex_init_no_inherit(rk_mutex_t *m) { init(m, 0); }

void rk_mutex_reprioritize(rk_task_t *t)
{
    while (t) {
        uint8_t p = t->base_prio;
        for (rk_mutex_t *m = t->held; m; m = m->held_next) {
            if (m->inherit && !list_empty(&m->waiters)) {
                uint8_t w = list_first_task(&m->waiters)->prio;
                if (w > p)
                    p = w;
            }
        }
        if (p == t->prio)
            return;
        rk_set_prio(t, p);
        t = t->blocked_on ? t->blocked_on->owner : NULL;
    }
}

static void take(rk_mutex_t *m, rk_task_t *t)
{
    m->owner = t;
    m->held_next = t->held;
    t->held = m;
}

int rk_mutex_lock(rk_mutex_t *m, uint32_t timeout)
{
    RK_ASSERT(!port_in_isr());
    uint32_t key = port_enter();
    rk_task_t *self = rk_current;
    int r = RK_OK;

    if (!m->owner) {
        take(m, self);
        goto out;
    }
    /* Follow owner -> mutex it waits for -> owner ... If that reaches us,
     * blocking would deadlock. This includes relocking our own mutex. */
    for (rk_mutex_t *x = m; x; x = x->owner->blocked_on) {
        if (x->owner == self) {
            r = RK_EDEADLK;
            goto out;
        }
    }
    if (timeout == RK_NO_WAIT) {
        r = RK_ETIMEOUT;
        goto out;
    }
    self->blocked_on = m;
    rk_block(&m->waiters, timeout);
    rk_mutex_reprioritize(m->owner);
    port_exit(key);                  /* switches away here */
    return self->result;             /* on RK_OK, unlock made us the owner */
out:
    port_exit(key);
    return r;
}

int rk_mutex_unlock(rk_mutex_t *m)
{
    RK_ASSERT(!port_in_isr());
    uint32_t key = port_enter();
    rk_task_t *self = rk_current;
    if (m->owner != self) {
        port_exit(key);
        return RK_EPERM;
    }
    rk_mutex_t **pp = &self->held;
    while (*pp != m)
        pp = &(*pp)->held_next;
    *pp = m->held_next;
    m->owner = NULL;

    /* Hand over directly, so that nobody can grab it before the waiter runs. */
    if (!list_empty(&m->waiters)) {
        rk_task_t *w = list_first_task(&m->waiters);
        rk_wake(w, RK_OK);
        take(m, w);
        rk_mutex_reprioritize(w);
    }
    rk_mutex_reprioritize(self);
    rk_resched();
    port_exit(key);
    return RK_OK;
}
