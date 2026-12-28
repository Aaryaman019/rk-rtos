/* Scheduler, time and tasks.
 *
 * Invariants (checked by rk_check):
 *  - bit p of ready_map is set iff ready[p] is non-empty
 *  - a READY task, including the running one, is in ready[t->prio]
 *  - a BLOCKED task is in at least one of {a wait list, the timeout list}
 *  - wait lists are sorted by priority, FIFO among equals
 *  - the timeout list is sorted by wake_tick
 */
#include <string.h>
#include "internal.h"

#define STACK_FILL 0xA5u

rk_task_t *volatile rk_current;

static rk_list_t ready[RK_NUM_PRIO];
static uint32_t  ready_map;
static rk_list_t timeouts;
static volatile uint32_t ticks;
static uint32_t  last_switch;
static int       running;
static rk_task_t *all_tasks;

static rk_task_t idle_task;
RK_STACK(idle_stack, 512);

/* Signed difference makes the comparison correct across tick wraparound. */
static inline int tick_before(uint32_t a, uint32_t b) { return (int32_t)(a - b) < 0; }

/* ---- ready lists ---- */

static void ready_insert(rk_task_t *t, int at_head)
{
    rk_list_t *l = &ready[t->prio];
    list_insert_before(at_head ? l->next : l, &t->link);
    ready_map |= 1u << t->prio;
}

static void ready_remove(rk_task_t *t)
{
    list_remove(&t->link);
    if (list_empty(&ready[t->prio]))
        ready_map &= ~(1u << t->prio);
}

static rk_task_t *highest_ready(void)
{
    /* idle is always ready, so ready_map is never 0 */
    return list_first_task(&ready[31u - (uint32_t)__builtin_clz(ready_map)]);
}

void rk_resched(void)
{
    if (running && highest_ready() != rk_current)
        port_pend_switch();
}

/* PendSV calls this between saving one context and restoring the next. */
void rk_switch_context(void)
{
    rk_task_t *prev = rk_current, *next = highest_ready();
    uint32_t now = rk_timestamp();
    prev->runtime += now - last_switch;
    last_switch = now;
    if (next != prev) {
        rk_trace(TR_SWITCH, next, next->prio);
        rk_current = next;
    }
}

/* ---- blocking and waking ---- */

static void waitq_insert(rk_list_t *q, rk_task_t *t)
{
    rk_node_t *n = q->next;
    while (n != q && container_of(n, rk_task_t, link)->prio >= t->prio)
        n = n->next;
    list_insert_before(n, &t->link);
}

static void timeout_insert(rk_task_t *t, uint32_t wake_tick)
{
    rk_node_t *n = timeouts.next;
    t->wake_tick = wake_tick;
    while (n != &timeouts &&
           !tick_before(wake_tick, container_of(n, rk_task_t, tlink)->wake_tick))
        n = n->next;
    list_insert_before(n, &t->tlink);
}

/* Marks the current task blocked. The switch itself happens in PendSV, as soon
 * as the caller unmasks interrupts; the caller then reads t->result. */
void rk_block(rk_list_t *waitq, uint32_t timeout)
{
    rk_task_t *t = rk_current;
    RK_ASSERT(running && !port_in_isr() && t != &idle_task);
    RK_ASSERT(timeout == RK_FOREVER || timeout < 0x80000000u);
    ready_remove(t);
    t->state = RK_BLOCKED;
    t->waitq = waitq;
    if (waitq)
        waitq_insert(waitq, t);
    if (timeout != RK_FOREVER)
        timeout_insert(t, ticks + timeout);
    rk_trace(TR_BLOCK, t, 0);
    port_pend_switch();
}

void rk_wake(rk_task_t *t, int result)
{
    if (t->waitq)
        list_remove(&t->link);
    if (t->tlink.next)
        list_remove(&t->tlink);
    t->waitq = NULL;
    t->blocked_on = NULL;
    t->result = result;
    t->state = RK_READY;
    t->slice = RK_TIMESLICE;
    ready_insert(t, 0);
    rk_trace(TR_WAKE, t, 0);
}

/* Changes the effective priority and re-sorts whichever list t is in. */
void rk_set_prio(rk_task_t *t, uint8_t prio)
{
    if (t->state == RK_READY) {
        ready_remove(t);
        t->prio = prio;
        /* The running task keeps its turn within the new level. */
        ready_insert(t, t == rk_current);
    } else {
        t->prio = prio;
        if (t->waitq) {
            list_remove(&t->link);
            waitq_insert(t->waitq, t);
        }
    }
    rk_trace(TR_PRIO, t, prio);
}

/* ---- time ---- */

uint32_t rk_now(void) { return ticks; }

void rk_tick_advance(uint32_t n)
{
    uint32_t key = port_enter();
    ticks += n;
    while (!list_empty(&timeouts)) {
        rk_task_t *t = container_of(timeouts.next, rk_task_t, tlink);
        if (tick_before(ticks, t->wake_tick))
            break;
        rk_mutex_t *m = t->blocked_on;
        rk_wake(t, RK_ETIMEOUT);
        if (m)                       /* the owner loses this donor */
            rk_mutex_reprioritize(m->owner);
    }
    rk_task_t *c = rk_current;
    if (c->state == RK_READY && ready[c->prio].next != ready[c->prio].prev &&
        --c->slice == 0) {
        c->slice = RK_TIMESLICE;
        ready_remove(c);
        ready_insert(c, 0);
    }
    rk_resched();
    port_exit(key);
}

uint32_t rk_idle_ticks(void)
{
    if (ready_map != 1u)
        return 0;
    if (list_empty(&timeouts))
        return 0x7FFFFFFFu;
    return container_of(timeouts.next, rk_task_t, tlink)->wake_tick - ticks;
}

/* The port guarantees that no timeout falls inside the skipped interval. */
void rk_ticks_skip(uint32_t n) { ticks += n; }

void rk_yield(void)
{
    uint32_t key = port_enter();
    ready_remove(rk_current);
    ready_insert(rk_current, 0);
    rk_resched();
    port_exit(key);
}

void rk_delay(uint32_t n)
{
    if (n == 0) {
        rk_yield();
        return;
    }
    uint32_t key = port_enter();
    rk_block(NULL, n);
    port_exit(key);
}

int rk_delay_until(uint32_t *last, uint32_t period)
{
    uint32_t key = port_enter();
    int r = RK_ETIMEOUT;
    *last += period;
    if (tick_before(ticks, *last)) {
        rk_block(NULL, *last - ticks);
        r = RK_OK;
    }
    port_exit(key);
    return r;
}

/* ---- tasks ---- */

static void create(rk_task_t *t, const char *name, void (*fn)(void *), void *arg,
                   unsigned prio, void *stack, size_t size)
{
    RK_ASSERT(((uintptr_t)stack & 31u) == 0 && (size & 7u) == 0 && size >= 256);
    memset(t, 0, sizeof *t);
    memset(stack, STACK_FILL, size);
    t->name = name;
    t->base_prio = t->prio = (uint8_t)prio;
    t->slice = RK_TIMESLICE;
    t->stack = stack;
    t->stack_size = size;
    port_init_context(t, fn, arg);

    uint32_t key = port_enter();
    t->state = RK_READY;
    t->all_next = all_tasks;
    all_tasks = t;
    ready_insert(t, 0);
    rk_resched();
    port_exit(key);
}

void rk_task_create(rk_task_t *t, const char *name, void (*fn)(void *), void *arg,
                    unsigned prio, void *stack, size_t size)
{
    RK_ASSERT(prio >= 1 && prio < RK_NUM_PRIO);
    create(t, name, fn, arg, prio, stack, size);
}

void rk_task_exit(void)
{
    uint32_t key = port_enter();
    rk_task_t *t = rk_current, **pp = &all_tasks;
    RK_ASSERT(t->held == NULL);
    while (*pp != t)
        pp = &(*pp)->all_next;
    *pp = t->all_next;
    ready_remove(t);
    t->state = RK_DEAD;
    rk_trace(TR_BLOCK, t, 0);
    port_pend_switch();
    port_exit(key);
    for (;;) { }
}

rk_task_t *rk_task_self(void) { return rk_current; }

size_t rk_task_stack_unused(const rk_task_t *t)
{
    size_t n = RK_GUARD_BYTES;       /* the guard itself is not usable */
    while (n < t->stack_size && t->stack[n] == STACK_FILL)
        n++;
    return n - RK_GUARD_BYTES;
}

/* ---- startup ---- */

static void idle_main(void *arg)
{
    (void)arg;
    for (;;)
        port_idle();
}

void rk_init(void)
{
    for (unsigned i = 0; i < RK_NUM_PRIO; i++)
        list_init(&ready[i]);
    list_init(&timeouts);
    ready_map = 0;
    ticks = RK_INITIAL_TICK;
    all_tasks = NULL;
    rk_current = NULL;
    running = 0;
    create(&idle_task, "idle", idle_main, NULL, 0, idle_stack, sizeof idle_stack);
}

void rk_start(void)
{
    port_enter();                    /* unmasked by the SVC handler */
    rk_current = highest_ready();
    last_switch = rk_timestamp();
    running = 1;
    rk_trace(TR_SWITCH, rk_current, rk_current->prio);
    port_start();
}

/* ---- self-check ---- */

static const char *check_locked(void)
{
    for (unsigned p = 0; p < RK_NUM_PRIO; p++) {
        if ((int)(ready_map >> p & 1u) == list_empty(&ready[p]))
            return "ready_map disagrees with ready list";
        for (rk_node_t *n = ready[p].next; n != &ready[p]; n = n->next) {
            rk_task_t *t = container_of(n, rk_task_t, link);
            if (n->next->prev != n) return "ready list links broken";
            if (t->state != RK_READY || t->prio != p) return "wrong task in ready list";
        }
    }
    for (rk_node_t *n = timeouts.next; n != &timeouts; n = n->next) {
        rk_task_t *t = container_of(n, rk_task_t, tlink);
        if (t->state != RK_BLOCKED) return "non-blocked task has a timeout";
        if (n->next != &timeouts &&
            tick_before(container_of(n->next, rk_task_t, tlink)->wake_tick, t->wake_tick))
            return "timeout list not sorted";
    }
    for (rk_task_t *t = all_tasks; t; t = t->all_next) {
        uint8_t want = t->base_prio;
        if (t->state == RK_BLOCKED && !t->waitq && !t->tlink.next)
            return "task blocked with nothing to wake it";
        if (t->waitq)
            for (rk_node_t *n = t->waitq->next; n->next != t->waitq; n = n->next)
                if (container_of(n, rk_task_t, link)->prio <
                    container_of(n->next, rk_task_t, link)->prio)
                    return "wait list not sorted";
        for (rk_mutex_t *m = t->held; m; m = m->held_next) {
            if (m->owner != t) return "held mutex has another owner";
            if (m->inherit && !list_empty(&m->waiters) &&
                list_first_task(&m->waiters)->prio > want)
                want = list_first_task(&m->waiters)->prio;
        }
        if (t->prio != want) return "effective priority is wrong";
    }
    return NULL;
}

const char *rk_check(void)
{
    uint32_t key = port_enter();
    const char *r = check_locked();
    port_exit(key);
    return r;
}
