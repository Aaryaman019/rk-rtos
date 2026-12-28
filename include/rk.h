/* RK: a small preemptive RTOS kernel for ARMv7E-M. Public API. */
#ifndef RK_H
#define RK_H

#include <stddef.h>
#include <stdint.h>
#include "rk_config.h"

typedef enum {
    RK_OK        =  0,
    RK_ETIMEOUT  = -1,   /* timed out, or would block with timeout 0 */
    RK_EDEADLK   = -2,   /* locking would complete a cycle of owners */
    RK_EPERM     = -3,   /* unlock by a task that is not the owner */
    RK_EOVERFLOW = -4,   /* semaphore already at its maximum */
} rk_err_t;

#define RK_NO_WAIT   0u
#define RK_FOREVER   0xFFFFFFFFu     /* finite timeouts must be < 2^31 ticks */
#define RK_MS(ms)    ((uint32_t)(((uint64_t)(ms) * RK_TICK_HZ + 999u) / 1000u))

/* ---- objects (statically allocated by the user, fields are private) ---- */

typedef struct rk_node { struct rk_node *next, *prev; } rk_node_t;
typedef rk_node_t rk_list_t;

typedef enum { RK_DEAD = 0, RK_READY, RK_BLOCKED } rk_state_t;

struct rk_mutex;

typedef struct rk_task {
    uint32_t *sp;                /* offset 0: used by port_asm.S */
    uint32_t  guard_rbar;        /* offset 4: used by port_asm.S */

    rk_node_t link;              /* in a ready list or a wait list */
    rk_node_t tlink;             /* in the timeout list */
    uint32_t  wake_tick;

    uint8_t   base_prio;         /* assigned priority */
    uint8_t   prio;              /* effective priority, >= base_prio */
    uint8_t   state;
    uint8_t   slice;

    rk_list_t *waitq;            /* list we are blocked on, or NULL */
    struct rk_mutex *blocked_on; /* mutex we are blocked on, or NULL */
    struct rk_mutex *held;       /* mutexes we own */
    void     *xfer;              /* queue item to copy to/from */
    int       result;            /* result handed over by the waker */

    const char *name;
    uint8_t  *stack;
    size_t    stack_size;
    uint32_t  runtime;           /* timestamp units, wraps */
    struct rk_task *all_next;
} rk_task_t;

typedef struct rk_mutex {
    rk_task_t *owner;
    rk_list_t  waiters;
    struct rk_mutex *held_next;
    uint8_t    inherit;
} rk_mutex_t;

typedef struct { uint32_t count, max; rk_list_t waiters; } rk_sem_t;

typedef struct {
    uint8_t *buf;
    size_t   item_size;
    uint32_t capacity, count, head;
    rk_list_t senders, receivers;
} rk_queue_t;

/* An MPU guard needs its region aligned to its size. */
#define RK_STACK(name, bytes) \
    static uint8_t name[((bytes) + 31u) & ~31u] __attribute__((aligned(32)))

/* ---- kernel ---- */

void     rk_init(void);
void     rk_start(void) __attribute__((noreturn));
uint32_t rk_now(void);

/* ---- tasks: priority 1 (lowest) .. 31 (highest); 0 is the idle task ---- */

void rk_task_create(rk_task_t *t, const char *name, void (*fn)(void *), void *arg,
                    unsigned prio, void *stack, size_t stack_size);
void rk_task_exit(void) __attribute__((noreturn));   /* also: return from fn */
rk_task_t *rk_task_self(void);
size_t rk_task_stack_unused(const rk_task_t *t);     /* high-water mark */

void rk_yield(void);
void rk_delay(uint32_t ticks);
/* Periodic wait. Returns RK_ETIMEOUT if the deadline had already passed. */
int  rk_delay_until(uint32_t *last, uint32_t period);

/* ---- mutex: not usable from interrupts, not recursive ---- */

void rk_mutex_init(rk_mutex_t *m);              /* with priority inheritance */
void rk_mutex_init_no_inherit(rk_mutex_t *m);   /* for demonstrating inversion */
int  rk_mutex_lock(rk_mutex_t *m, uint32_t timeout);
int  rk_mutex_unlock(rk_mutex_t *m);

/* ---- semaphore: give is interrupt-safe; take is too with RK_NO_WAIT ---- */

void rk_sem_init(rk_sem_t *s, uint32_t initial, uint32_t max);
int  rk_sem_take(rk_sem_t *s, uint32_t timeout);
int  rk_sem_give(rk_sem_t *s);

/* ---- queue of fixed-size items: interrupt-safe with RK_NO_WAIT ---- */

void rk_queue_init(rk_queue_t *q, void *buf, size_t item_size, uint32_t capacity);
int  rk_queue_send(rk_queue_t *q, const void *item, uint32_t timeout);
int  rk_queue_recv(rk_queue_t *q, void *item, uint32_t timeout);

/* ---- diagnostics ---- */

const char *rk_check(void);   /* walks every kernel structure; NULL if sane */
void rk_trace_reset(void);
void rk_trace_dump(void (*print)(const char *fmt, ...));

/* ---- provided by the board support package ---- */

/* Free-running 32-bit up-counter at RK_CPU_HZ, from the same clock as SysTick.
 * Must keep counting during WFI: tickless idle takes its time from it. */
uint32_t rk_timestamp(void);
void rk_panic(const char *what, const char *task, uint32_t a, uint32_t b)
    __attribute__((noreturn));

#endif
