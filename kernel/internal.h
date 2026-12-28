#ifndef RK_INTERNAL_H
#define RK_INTERNAL_H

#include "rk.h"
#include "port.h"

#define RK_STR2(x) #x
#define RK_STR(x)  RK_STR2(x)
#define RK_ASSERT(c) \
    do { if (!(c)) rk_panic("assert " __FILE__ ":" RK_STR(__LINE__) " " #c, \
                            rk_current ? rk_current->name : "-", 0, 0); } while (0)

#define container_of(p, type, member) \
    ((type *)((char *)(p) - offsetof(type, member)))

/* Circular doubly-linked list with a sentinel: O(1) unlink, no NULL cases. */
static inline void list_init(rk_list_t *l) { l->next = l->prev = l; }
static inline int  list_empty(const rk_list_t *l) { return l->next == l; }
static inline void list_insert_before(rk_node_t *pos, rk_node_t *n)
{
    n->next = pos; n->prev = pos->prev;
    pos->prev->next = n; pos->prev = n;
}
static inline void list_remove(rk_node_t *n)
{
    n->prev->next = n->next; n->next->prev = n->prev;
    n->next = n->prev = NULL;
}
static inline rk_task_t *list_first_task(const rk_list_t *l)
{
    return container_of(l->next, rk_task_t, link);
}

extern rk_task_t *volatile rk_current;

/* Everything below must be called with kernel interrupts masked. */
void rk_block(rk_list_t *waitq, uint32_t timeout);
void rk_wake(rk_task_t *t, int result);
void rk_resched(void);
void rk_set_prio(rk_task_t *t, uint8_t prio);
void rk_mutex_reprioritize(rk_task_t *t);

/* Kernel <-> port */
void     rk_switch_context(void);      /* called by PendSV */
void     rk_tick_advance(uint32_t n);  /* called by SysTick */
uint32_t rk_idle_ticks(void);          /* ticks we may sleep; 0 = do not */
void     rk_ticks_skip(uint32_t n);    /* account for slept ticks */

enum { TR_SWITCH, TR_BLOCK, TR_WAKE, TR_PRIO };
#if RK_TRACE_EVENTS
void rk_trace(int type, const rk_task_t *t, uint32_t arg);
#else
#define rk_trace(type, t, arg) ((void)0)
#endif

#endif
