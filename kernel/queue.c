/* Message queue, copying fixed-size items.
 *
 * A blocked task leaves a pointer to its item in t->xfer and the other side
 * does the copy, so a woken task is already finished. Receivers wait only while
 * the queue is empty and senders only while it is full. Copies run with kernel
 * interrupts masked: keep items small, or send pointers. */
#include <string.h>
#include "internal.h"

void rk_queue_init(rk_queue_t *q, void *buf, size_t item_size, uint32_t capacity)
{
    RK_ASSERT(item_size > 0 && capacity > 0);
    q->buf = buf;
    q->item_size = item_size;
    q->capacity = capacity;
    q->count = q->head = 0;
    list_init(&q->senders);
    list_init(&q->receivers);
}

static void push(rk_queue_t *q, const void *item)
{
    uint32_t tail = q->head + q->count;
    if (tail >= q->capacity)
        tail -= q->capacity;
    memcpy(q->buf + tail * q->item_size, item, q->item_size);
    q->count++;
}

static void pop(rk_queue_t *q, void *item)
{
    memcpy(item, q->buf + q->head * q->item_size, q->item_size);
    if (++q->head == q->capacity)
        q->head = 0;
    q->count--;
}

int rk_queue_send(rk_queue_t *q, const void *item, uint32_t timeout)
{
    uint32_t key = port_enter();
    int r = RK_OK;
    if (!list_empty(&q->receivers)) {
        rk_task_t *w = list_first_task(&q->receivers);
        memcpy(w->xfer, item, q->item_size);
        rk_wake(w, RK_OK);
        rk_resched();
    } else if (q->count < q->capacity) {
        push(q, item);
    } else if (timeout == RK_NO_WAIT) {
        r = RK_ETIMEOUT;
    } else {
        rk_task_t *self = rk_current;
        self->xfer = (void *)item;
        rk_block(&q->senders, timeout);
        port_exit(key);
        return self->result;
    }
    port_exit(key);
    return r;
}

int rk_queue_recv(rk_queue_t *q, void *item, uint32_t timeout)
{
    uint32_t key = port_enter();
    int r = RK_OK;
    if (q->count) {
        pop(q, item);
        if (!list_empty(&q->senders)) {
            rk_task_t *w = list_first_task(&q->senders);
            push(q, w->xfer);
            rk_wake(w, RK_OK);
            rk_resched();
        }
    } else if (timeout == RK_NO_WAIT) {
        r = RK_ETIMEOUT;
    } else {
        rk_task_t *self = rk_current;
        self->xfer = item;
        rk_block(&q->receivers, timeout);
        port_exit(key);
        return self->result;
    }
    port_exit(key);
    return r;
}
