/* Scheduler event trace. Records until the buffer is full, then stops, so a
 * dump always starts at the reset. tools/trace.py decodes the dump. */
#include "internal.h"

#if RK_TRACE_EVENTS
static struct { uint32_t ts; const char *name; uint8_t type, arg; } ev[RK_TRACE_EVENTS];
static uint32_t n_ev;

void rk_trace(int type, const rk_task_t *t, uint32_t arg)
{
    if (n_ev < RK_TRACE_EVENTS) {
        ev[n_ev].ts = rk_timestamp();
        ev[n_ev].name = t->name;
        ev[n_ev].type = (uint8_t)type;
        ev[n_ev].arg = (uint8_t)arg;
        n_ev++;
    }
}

void rk_trace_reset(void)
{
    uint32_t key = port_enter();
    n_ev = 0;
    rk_trace(TR_SWITCH, rk_current, rk_current->prio);
    port_exit(key);
}

void rk_trace_dump(void (*print)(const char *fmt, ...))
{
    static const char code[] = "SBWP";
    uint32_t key = port_enter();
    uint32_t n = n_ev;
    n_ev = RK_TRACE_EVENTS;          /* freeze while printing */
    port_exit(key);
    print("TRACE-BEGIN %u\n", RK_CPU_HZ);
    for (uint32_t i = 0; i < n; i++)
        print("%u %c %s %u\n", ev[i].ts - ev[0].ts, code[ev[i].type], ev[i].name, ev[i].arg);
    print("TRACE-END\n");
}
#else
void rk_trace_reset(void) { }
void rk_trace_dump(void (*print)(const char *fmt, ...)) { (void)print; }
#endif
