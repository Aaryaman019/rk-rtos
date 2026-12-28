/* On-target test suite. The runner task has priority 10 and spawns workers
 * above or below itself. RK_INITIAL_TICK places the 2^32 tick wraparound a few
 * seconds into the run, so timeouts are exercised across it. */
#include <string.h>
#include "bsp.h"
#include "rk.h"

#define RUNNER_PRIO 10
#define NW 5
static rk_task_t runner, w[NW];
RK_STACK(s_runner, 2048);
static uint8_t s_w[NW][1024] __attribute__((aligned(32)));

static int failures, checks;
#define CHECK(c) do { checks++; if (!(c)) { failures++; \
    bsp_printf("    FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { int32_t a_ = (int32_t)(a), b_ = (int32_t)(b); checks++; \
    if (a_ != b_) { failures++; bsp_printf("    FAIL %s:%d  %s = %d, expected %s = %d\n", \
    __FILE__, __LINE__, #a, a_, #b, b_); } } while (0)

static void spawn(int i, void (*fn)(void *), void *arg, unsigned prio)
{
    static const char *const names[NW] = { "w0", "w1", "w2", "w3", "w4" };
    rk_task_create(&w[i], names[i], fn, arg, prio, s_w[i], sizeof s_w[i]);
}
static void join_all(void)
{
    for (int i = 0; i < NW; i++)
        while (w[i].state != RK_DEAD)
            rk_delay(1);
    const char *e = rk_check();
    CHECK(e == NULL);
    if (e) bsp_printf("    invariant: %s\n", e);
}
static void burn_ticks(uint32_t n)   /* wall-clock busy wait */
{
    uint32_t t0 = rk_timestamp();
    while (rk_timestamp() - t0 < n * (RK_CPU_HZ / RK_TICK_HZ)) { }
}

static char log_buf[64];
static volatile uint32_t log_n;
static void log_reset(void) { memset(log_buf, 0, sizeof log_buf); log_n = 0; }
static void log_c(char c) { log_buf[log_n++] = c; }

/* ---- scheduling ---- */

static void t_log_arg(void *a) { log_c((char)(uintptr_t)a); }

static void test_preemption(void)
{
    log_reset();
    log_c('a');
    spawn(0, t_log_arg, (void *)'H', 20);     /* runs before spawn returns */
    log_c('b');
    spawn(1, t_log_arg, (void *)'L', 5);      /* runs once we block */
    spawn(2, t_log_arg, (void *)'M', 6);
    log_c('c');
    join_all();
    CHECK(strcmp(log_buf, "aHbcML") == 0);
}

static volatile uint32_t spin_count[3];
static volatile int spin_stop;
static void t_spinner(void *a)
{
    while (!spin_stop) spin_count[(uintptr_t)a]++;
}
static void test_round_robin(void)
{
    spin_stop = 0;
    memset((void *)spin_count, 0, sizeof spin_count);
    for (uintptr_t i = 0; i < 3; i++) spawn((int)i, t_spinner, (void *)i, 5);
    rk_delay(30 * RK_TIMESLICE);
    spin_stop = 1;
    uint32_t lo = 0xFFFFFFFFu, hi = 0;
    for (int i = 0; i < 3; i++) {
        if (spin_count[i] < lo) lo = spin_count[i];
        if (spin_count[i] > hi) hi = spin_count[i];
    }
    CHECK(lo > 0);
    CHECK(hi - lo < hi / 20);                 /* equal shares within 5 % */
    join_all();
}

static void t_yielder(void *a)
{
    for (int i = 0; i < 3; i++) { log_c((char)(uintptr_t)a); rk_yield(); }
}
static void test_yield(void)
{
    log_reset();
    spawn(0, t_yielder, (void *)'x', 5);
    spawn(1, t_yielder, (void *)'y', 5);
    join_all();
    CHECK(strcmp(log_buf, "xyxyxy") == 0);
}

/* ---- time ---- */

static void test_delay(void)
{
    rk_delay(1);
    uint32_t t0 = rk_now();
    rk_delay(7);
    CHECK_EQ(rk_now() - t0, 7);

    uint32_t last = rk_now(), start = last;
    for (int i = 0; i < 5; i++) {
        burn_ticks((uint32_t)i % 3);
        CHECK_EQ(rk_delay_until(&last, 10), RK_OK);
    }
    CHECK_EQ(rk_now() - start, 50);           /* the work caused no drift */
    burn_ticks(12);
    CHECK_EQ(rk_delay_until(&last, 10), RK_ETIMEOUT);
}

static volatile uint32_t isr_hits;
static void isr_count(void) { isr_hits++; }

/* rk_now() against an independent hardware timer. */
static int32_t tick_error_cycles(uint32_t n_ticks, uint32_t step)
{
    rk_delay(1);
    uint32_t c0 = rk_timestamp(), t0 = rk_now();
    while (rk_now() - t0 < n_ticks) rk_delay(step);
    uint32_t dt = rk_now() - t0;
    return (int32_t)(rk_timestamp() - c0 - dt * (RK_CPU_HZ / RK_TICK_HZ));
}
static void test_tick_accuracy(void)
{
    int32_t e = tick_error_cycles(2000, 50);
    bsp_printf("    40 sleeps of 50 ticks: %d cycles off in 2 s\n", e);
    if (RK_WFI_POLL) CHECK(e > -250 && e < 250);        /* 0.01 tick in 2000 */

    /* Interrupts that end the sleep early, at a period unrelated to the tick. */
    isr_hits = 0;
    bsp_timer_start(33333, 0x80, isr_count);
    e = tick_error_cycles(2000, 50);
    bsp_timer_stop();
    bsp_printf("    with %u early wakeups: %d cycles off in 2 s\n", isr_hits, e);
    CHECK(isr_hits > 1400);
    if (RK_WFI_POLL) CHECK(e > -250 && e < 250);

    rk_delay(1500);                           /* longer than SysTick can count */
}

/* ---- semaphore ---- */

static rk_sem_t sem;
static volatile uint32_t isr_gives, isr_every;
static volatile float isr_float;
static void isr_give(void)
{
    isr_float = isr_float * 1.5f + 1.0f;      /* clobbers FPU registers */
    isr_gives++;
    rk_sem_give(&sem);
}
static void t_sem_log(void *a)
{
    if (rk_sem_take(&sem, RK_FOREVER) == RK_OK) log_c((char)(uintptr_t)a);
}
static void test_semaphore(void)
{
    rk_sem_init(&sem, 1, 2);
    CHECK_EQ(rk_sem_take(&sem, RK_NO_WAIT), RK_OK);
    CHECK_EQ(rk_sem_take(&sem, RK_NO_WAIT), RK_ETIMEOUT);
    uint32_t t0 = rk_now();
    CHECK_EQ(rk_sem_take(&sem, 5), RK_ETIMEOUT);
    CHECK_EQ(rk_now() - t0, 5);
    CHECK_EQ(rk_sem_give(&sem), RK_OK);
    CHECK_EQ(rk_sem_give(&sem), RK_OK);
    CHECK_EQ(rk_sem_give(&sem), RK_EOVERFLOW);

    /* Waiters wake by priority, FIFO among equals. */
    rk_sem_init(&sem, 0, 4);
    log_reset();
    spawn(0, t_sem_log, (void *)'1', 11);
    spawn(1, t_sem_log, (void *)'2', 13);
    spawn(2, t_sem_log, (void *)'3', 11);
    spawn(3, t_sem_log, (void *)'4', 12);
    for (int i = 0; i < 4; i++) rk_sem_give(&sem);
    join_all();
    CHECK(strcmp(log_buf, "2413") == 0);
}
static void test_semaphore_from_isr(void)
{
    rk_sem_init(&sem, 0, 1);
    isr_gives = 0;
    bsp_timer_start(RK_CPU_HZ / 700, RK_KERNEL_IRQ_PRIO, isr_give);
    int ok = 0;
    for (int i = 0; i < 200; i++) ok += rk_sem_take(&sem, 10) == RK_OK;
    uint32_t gives = isr_gives;
    bsp_timer_stop();
    CHECK_EQ(ok, 200);
    CHECK_EQ(gives, 200);
}

/* ---- mutex ---- */

static rk_mutex_t ma, mb;
static volatile int res[NW];

static void t_hold_a(void *arg)               /* hold A for some CPU time */
{
    CHECK_EQ(rk_mutex_lock(&ma, RK_FOREVER), RK_OK);
    burn_ticks((uint32_t)(uintptr_t)arg);
    rk_mutex_unlock(&ma);
    log_c('u');
}
static void t_hold_b_then_a(void *arg)
{
    (void)arg;
    CHECK_EQ(rk_mutex_lock(&mb, RK_FOREVER), RK_OK);
    CHECK_EQ(rk_mutex_lock(&ma, RK_FOREVER), RK_OK);
    rk_mutex_unlock(&ma);
    rk_mutex_unlock(&mb);
}
static void t_lock_a(void *arg)
{
    res[0] = rk_mutex_lock(&ma, (uint32_t)(uintptr_t)arg);
    if (res[0] == RK_OK) { log_c('A'); rk_mutex_unlock(&ma); }
}
static void t_lock_b(void *arg)
{
    res[1] = rk_mutex_lock(&mb, (uint32_t)(uintptr_t)arg);
    if (res[1] == RK_OK) { log_c('B'); rk_mutex_unlock(&mb); }
}

static void test_mutex_basic(void)
{
    rk_mutex_init(&ma);
    CHECK_EQ(rk_mutex_lock(&ma, RK_FOREVER), RK_OK);
    CHECK_EQ(rk_mutex_lock(&ma, RK_FOREVER), RK_EDEADLK);
    spawn(0, t_lock_a, (void *)RK_NO_WAIT, 12);
    CHECK_EQ(res[0], RK_ETIMEOUT);
    CHECK_EQ(rk_mutex_unlock(&ma), RK_OK);
    CHECK_EQ(rk_mutex_unlock(&ma), RK_EPERM);
    join_all();
}

/* Boosted owners outrank the runner, so a still higher task looks at them. */
static volatile int seen0, seen1, seen_ok;
static void t_observer(void *arg)
{
    (void)arg;
    rk_delay(1);
    seen0 = w[0].prio;
    seen1 = w[1].prio;
    seen_ok = rk_check() == NULL;
}
static void test_inheritance_chain(void)
{
    /* w2(20) -> B -> w1(6) -> A -> w0(5): both owners must rise to 20. */
    rk_mutex_init(&ma);
    rk_mutex_init(&mb);
    log_reset();
    spawn(0, t_hold_a, (void *)8, 5);
    rk_delay(2);
    spawn(1, t_hold_b_then_a, NULL, 6);
    rk_delay(1);
    CHECK_EQ(w[0].prio, 6);
    spawn(3, t_observer, NULL, 25);
    spawn(2, t_lock_b, (void *)RK_FOREVER, 20);
    join_all();
    CHECK_EQ(seen0, 20);
    CHECK_EQ(seen1, 20);
    CHECK(seen_ok);
    CHECK(strcmp(log_buf, "Bu") == 0);        /* w0 drops to 5 on unlock */
}

static void test_inheritance_timeout(void)
{
    /* When the donor gives up, the donation must be withdrawn. */
    rk_mutex_init(&ma);
    log_reset();
    spawn(0, t_hold_a, (void *)20, 5);
    rk_delay(2);
    spawn(1, t_lock_a, (void *)5, 9);
    rk_delay(1);
    CHECK_EQ(w[0].prio, 9);
    rk_delay(3);
    CHECK_EQ(w[0].prio, 9);
    rk_delay(3);
    CHECK_EQ(res[0], RK_ETIMEOUT);
    CHECK_EQ(w[0].prio, 5);
    join_all();
}

static void test_inheritance_two_mutexes(void)
{
    /* Releasing one mutex must keep the donation received through the other. */
    rk_mutex_init(&ma);
    rk_mutex_init(&mb);
    log_reset();
    rk_mutex_lock(&ma, RK_FOREVER);
    rk_mutex_lock(&mb, RK_FOREVER);
    spawn(0, t_lock_a, (void *)RK_FOREVER, 15);
    spawn(1, t_lock_b, (void *)RK_FOREVER, 20);
    CHECK_EQ(rk_task_self()->prio, 20);
    rk_mutex_unlock(&mb);
    CHECK_EQ(rk_task_self()->prio, 15);
    CHECK(strcmp(log_buf, "B") == 0);
    rk_mutex_unlock(&ma);
    CHECK_EQ(rk_task_self()->prio, RUNNER_PRIO);
    CHECK(strcmp(log_buf, "BA") == 0);
    join_all();
}

static void t_deadlock(void *arg)
{
    (void)arg;
    rk_mutex_lock(&mb, RK_FOREVER);
    res[2] = rk_mutex_lock(&ma, RK_FOREVER);  /* blocks: the runner has A */
    rk_mutex_unlock(&ma);
    rk_mutex_unlock(&mb);
}
static void test_deadlock_detected(void)
{
    rk_mutex_init(&ma);
    rk_mutex_init(&mb);
    rk_mutex_lock(&ma, RK_FOREVER);
    spawn(0, t_deadlock, NULL, 12);
    CHECK_EQ(rk_mutex_lock(&mb, RK_FOREVER), RK_EDEADLK);
    rk_mutex_unlock(&ma);
    CHECK_EQ(res[2], RK_OK);
    join_all();
}

/* ---- queue ---- */

typedef struct { uint32_t seq; uint8_t src, pad[7]; } msg_t;
static msg_t q_buf[4];
static rk_queue_t q;

static void t_send5(void *arg)
{
    (void)arg;
    for (uint32_t i = 0; i < 5; i++) {
        msg_t m = { .seq = i };
        rk_queue_send(&q, &m, RK_FOREVER);
        log_c((char)('0' + i));
    }
}
static void t_recv1(void *arg)
{
    msg_t m;
    res[(uintptr_t)arg] = rk_queue_recv(&q, &m, RK_FOREVER) == RK_OK ? (int)m.seq : -99;
}
static void test_queue(void)
{
    msg_t m = { 0 };
    rk_queue_init(&q, q_buf, sizeof(msg_t), 3);
    CHECK_EQ(rk_queue_recv(&q, &m, RK_NO_WAIT), RK_ETIMEOUT);
    CHECK_EQ(rk_queue_recv(&q, &m, 3), RK_ETIMEOUT);

    log_reset();
    spawn(0, t_send5, NULL, 12);              /* blocks on the 4th item */
    CHECK(strcmp(log_buf, "012") == 0);
    CHECK_EQ(rk_queue_send(&q, &m, RK_NO_WAIT), RK_ETIMEOUT);
    CHECK_EQ(rk_queue_send(&q, &m, 3), RK_ETIMEOUT);
    for (uint32_t i = 0; i < 5; i++) {
        CHECK_EQ(rk_queue_recv(&q, &m, RK_NO_WAIT), RK_OK);
        CHECK_EQ(m.seq, i);
    }
    CHECK(strcmp(log_buf, "01234") == 0);
    join_all();

    spawn(0, t_recv1, (void *)0, 11);         /* highest-priority receiver first */
    spawn(1, t_recv1, (void *)1, 12);
    m.seq = 100; rk_queue_send(&q, &m, RK_NO_WAIT);
    m.seq = 101; rk_queue_send(&q, &m, RK_NO_WAIT);
    CHECK_EQ(res[1], 100);
    CHECK_EQ(res[0], 101);
    join_all();
}

/* ---- context switch ---- */

/* Fills r4-r6, r8-r11 and s0-s31, spins across many preemptions, reads back. */
static int regs_survive(uint32_t seed, uint32_t spin)
{
    uint32_t in[39], out[39];
    for (uint32_t i = 0; i < 39; i++) in[i] = seed * 0x01000193u + i * 0x11111u;
    register uint32_t *pi __asm("r0") = in;
    register uint32_t *po __asm("r1") = out;
    register uint32_t n __asm("r2") = spin;
    __asm volatile(
        "vldmia r0!, {s0-s31}       \n"
        "ldmia  r0,  {r4-r6,r8-r11} \n"
        "1: subs r2, #1             \n"
        "bne 1b                     \n"
        "vstmia r1!, {s0-s31}       \n"
        "stmia  r1,  {r4-r6,r8-r11} \n"
        : "+r"(pi), "+r"(po), "+r"(n) : :
        "r4","r5","r6","r8","r9","r10","r11","cc","memory",
        "s0","s1","s2","s3","s4","s5","s6","s7","s8","s9","s10","s11","s12","s13",
        "s14","s15","s16","s17","s18","s19","s20","s21","s22","s23","s24","s25",
        "s26","s27","s28","s29","s30","s31");
    return memcmp(in, out, sizeof in) == 0;
}
static volatile uint32_t bad_regs;
static void t_regs(void *arg)
{
    for (uint32_t i = 0; i < 30; i++)
        if (!regs_survive((uint32_t)(uintptr_t)arg * 1000u + i, 90000)) bad_regs++;
}
static void test_register_preservation(void)
{
    bad_regs = 0;
    rk_sem_init(&sem, 0, 1);
    isr_gives = 0;
    bsp_timer_start(RK_CPU_HZ / 1700, 0x40, isr_give);
    for (uintptr_t i = 0; i < 3; i++) spawn((int)i, t_regs, (void *)(i + 1), 5);
    int switches = 0;
    while (w[0].state != RK_DEAD || w[1].state != RK_DEAD || w[2].state != RK_DEAD)
        switches += rk_sem_take(&sem, 10) == RK_OK;
    bsp_timer_stop();
    join_all();
    CHECK_EQ(bad_regs, 0);
    CHECK(switches > 300);
    bsp_printf("    FPU and integer state intact over %d preemptions\n", switches);
}

static void test_stack_watermark(void)
{
    spawn(0, t_log_arg, (void *)'z', 12);
    size_t idle_like = rk_task_stack_unused(&w[0]);
    CHECK(idle_like > 700 && idle_like < 1024 - 32);
    join_all();
}

/* ---- stress ---- */

static volatile uint32_t sent[2], sent_sum[2], recv_sum[2], recvd;
static volatile uint32_t shared, shared_check, lock_ok, lock_to;
static volatile int stop;

static uint32_t rnd(uint32_t *s) { *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5; return *s; }

static void t_producer(void *arg)
{
    uint32_t id = (uint32_t)(uintptr_t)arg, s = 0x1234u + id * 77u;
    while (!stop) {
        msg_t m = { .seq = rnd(&s), .src = (uint8_t)id };
        if (rk_queue_send(&q, &m, rnd(&s) % 3) == RK_OK) { sent[id]++; sent_sum[id] += m.seq; }
        if (rnd(&s) % 4 == 0) rk_delay(rnd(&s) % 3);
    }
}
static void t_consumer(void *arg)
{
    uint32_t s = 99;
    msg_t m;
    (void)arg;
    for (;;) {
        if (rk_queue_recv(&q, &m, 1 + rnd(&s) % 20) == RK_OK) { recv_sum[m.src] += m.seq; recvd++; }
        else if (stop) return;
        if (rnd(&s) % 8 == 0) rk_delay(1);
    }
}
static void t_locker(void *arg)
{
    uint32_t s = 5u + (uint32_t)(uintptr_t)arg * 31u;
    while (!stop) {
        if (rk_mutex_lock(&mb, rnd(&s) % 4) == RK_OK) {
            if (rk_mutex_lock(&ma, 1 + rnd(&s) % 4) == RK_OK) {
                uint32_t v = shared;          /* non-atomic on purpose */
                for (volatile uint32_t i = rnd(&s) % 2000; i; i--) { }
                shared = v + 1;
                rk_mutex_unlock(&ma);
                lock_ok++;
            } else lock_to++;
            rk_mutex_unlock(&mb);
        }
        rk_delay(rnd(&s) % 3);
    }
}
static void test_stress(void)
{
    rk_queue_init(&q, q_buf, sizeof(msg_t), 4);
    rk_mutex_init(&ma);
    rk_mutex_init(&mb);
    stop = 0;
    isr_hits = 0;
    bsp_timer_start(17777, 0x60, isr_count);
    spawn(0, t_producer, (void *)0, 6);
    spawn(1, t_producer, (void *)1, 12);
    spawn(2, t_consumer, NULL, 8);
    spawn(3, t_locker, (void *)3, 5);
    spawn(4, t_locker, (void *)4, 9);
    uint32_t s = 4242;
    const char *e = NULL;
    for (uint32_t end = rk_now() + 5000; (int32_t)(rk_now() - end) < 0 && !e; ) {
        if (rk_mutex_lock(&ma, 2) == RK_OK) {
            uint32_t v = shared;
            rk_delay(rnd(&s) % 3);
            shared = v + 1;
            shared_check++;
            rk_mutex_unlock(&ma);
        }
        e = rk_check();
        rk_delay(rnd(&s) % 3);
    }
    if (e) bsp_printf("    invariant: %s\n", e);
    CHECK(e == NULL);
    stop = 1;
    join_all();
    bsp_timer_stop();
    CHECK_EQ(recvd, sent[0] + sent[1]);
    CHECK_EQ(recv_sum[0], sent_sum[0]);
    CHECK_EQ(recv_sum[1], sent_sum[1]);
    CHECK_EQ(shared, lock_ok + shared_check);
    CHECK(recvd > 1000 && lock_ok > 100 && lock_to > 10);
    bsp_printf("    %u messages, %u critical sections, %u lock timeouts\n",
               recvd, shared, lock_to);
}

static void test_wraparound_happened(void)
{
    CHECK((int32_t)RK_INITIAL_TICK < 0 && rk_now() < 0x80000000u);
}

/* ---- runner ---- */

#define T(f) { #f, f }
static const struct { const char *name; void (*fn)(void); } tests[] = {
    T(test_preemption), T(test_round_robin), T(test_yield),
    T(test_delay), T(test_tick_accuracy),
    T(test_semaphore), T(test_semaphore_from_isr),
    T(test_mutex_basic), T(test_inheritance_chain), T(test_inheritance_timeout),
    T(test_inheritance_two_mutexes), T(test_deadlock_detected),
    T(test_queue), T(test_register_preservation), T(test_stack_watermark),
    T(test_stress), T(test_wraparound_happened),
};

static void runner_main(void *arg)
{
    (void)arg;
    int failed = 0, n = (int)(sizeof tests / sizeof tests[0]);
    for (int i = 0; i < n; i++) {
        int before = failures;
        tests[i].fn();
        failed += failures != before;
        bsp_printf("%s %s\n", failures == before ? "ok  " : "FAIL", tests[i].name);
    }
    bsp_printf("%d/%d tests passed, %d checks\n", n - failed, n, checks);
    bsp_exit(failed != 0);
}

int main(void)
{
    bsp_init();
    rk_init();
    rk_task_create(&runner, "runner", runner_main, NULL, RUNNER_PRIO, s_runner, sizeof s_runner);
    rk_start();
}
