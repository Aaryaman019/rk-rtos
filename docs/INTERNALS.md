# How RK works

Suggested reading order: `kernel/internal.h`, `kernel/sched.c`,
`arch/cortex-m4f/port_asm.S`, `kernel/sem.c`, `kernel/mutex.c`, then `port.c`.

## 1. Choosing a task

`ready[32]` holds one circular list per priority, and bit *p* of `ready_map` is set
when `ready[p]` is non-empty. The highest priority is `31 - CLZ(ready_map)`: one
instruction, whatever the number of tasks. The idle task never blocks, so the map is
never zero.

The running task stays in its ready list, at the head. Preemption therefore needs no
list operation, and a preempted task resumes ahead of its equals. Only a used-up time
slice or `rk_yield()` moves it to the tail.

## 2. The context switch

Kernel code never switches directly. It changes the lists, then sets PENDSVSET.
PendSV has the lowest priority, so it runs after all other handlers finish. Several
wakeups inside nested interrupts then cost one switch.

On exception entry the hardware pushes r0-r3, r12, lr, pc and xPSR to the process
stack. The AAPCS says a function may clobber exactly these, which is why handlers can
be plain C. PendSV pushes the rest:

    high   [ s0-s15, FPSCR, reserved ]   hardware, only if the task used the FPU
           [ r0-r3 r12 lr pc xPSR    ]   hardware
           [ s16-s31                 ]   PendSV, only if the task used the FPU
    low    [ r4-r11, EXC_RETURN      ]   PendSV   <- task->sp

EXC_RETURN is saved per task because its bit 4 says which hardware frame is on that
stack. Returning with another task's value would pop the wrong size.

Lazy stacking: at exception entry the hardware only *reserves* space for s0-s15, and
fills it at the first FPU instruction in a handler. In PendSV that is the `vstmdb`.
An interrupt that uses no floating point pays nothing.

A new task gets a hand-built stack that looks as if PendSV had saved it. Starting and
resuming are then the same operation. The saved lr is `rk_task_exit`, so returning
from a task function ends the task.

## 3. Critical sections

`port_enter()` raises BASEPRI to 0x20. That masks every interrupt with a priority
value of 0x20 or higher. Lower values (0x00, 0x10) are never masked and so must never
call the kernel. PRIMASK would be simpler but would delay those as well.

`msr basepri_max` only raises the level, so sections nest: each saves the old value
and restores it.

## 4. Blocking

`rk_block()` moves the current task to a wait list, pends PendSV and returns, still in
the critical section. The switch happens at `port_exit()`: once BASEPRI drops, the
ISB forces PendSV to be taken before the next instruction. When the task is resumed
it continues from there and reads `self->result`, which its waker filled in.

**Direct handoff.** The waker completes the operation for the sleeper. It does not
increment the count, it makes the waiter the owner, or it copies the item straight
into the waiter's buffer. A woken task never has to re-check and block again, and no
third task can take the object in between.

A blocked task can be in two lists, a wait list (`link`) and the timeout list
(`tlink`). Whichever event comes first removes it from both, inside one critical
section.

## 5. Priority inheritance

The rule: *effective priority = max(base priority, priority of the first waiter on
each mutex held)*.

`rk_mutex_reprioritize(t)` evaluates it. If the result changed and `t` is itself
blocked on a mutex, it repeats for that mutex's owner. Lock, unlock and timeout all
call this one function. Two cases are easy to get wrong:

- *Two mutexes held:* unlocking one must keep the boost received through the other.
- *Timeout:* when a waiter gives up, its boost must be withdrawn from the whole chain.

Changing the priority of a blocked task also re-sorts its wait list.

**Deadlock.** Before blocking, `rk_mutex_lock()` follows owner -> mutex it waits for
-> owner. If that reaches the caller, blocking would close a cycle and it returns
`RK_EDEADLK`. Every lock is checked, so no cycle ever exists and the walks terminate.

## 6. Time

Timeouts are kept in a list sorted by absolute wake tick, so the tick handler looks
only at the head. Insertion is O(n).

Ticks are compared as `(int32_t)(a - b) < 0`. This stays correct when the 32-bit
counter wraps (after 49.7 days at 1 kHz), as long as the two are less than 2^31 apart.

`rk_delay(n)` waits for *n* tick edges, which is between n-1 and n ticks of real time.

## 7. Tickless idle

When only idle is ready, `port_idle()` programs SysTick for one long period ending at
the next timeout, executes WFI, and adds the ticks that passed.

- PRIMASK is set during all of this. WFI still wakes on a pending interrupt, but its
  handler does not run until PRIMASK is cleared. No ISR can see a stale tick count.
- If the sleep ran to the end, SysTick is pending. The kernel adds n-1 ticks and the
  handler adds the last one, which also expires the timeout.
- SysTick has 24 bits: at 25 MHz the longest sleep is 671 ticks. Longer ones are split.

The first version computed the restart value from the old counter. Each stop and
restart lost about 40 cycles, and with 1500 early wakeups in 2 s the tick was 64,564
cycles late. Now `next_edge` holds the absolute timestamp of the next tick, and every
restart is computed from it. The same test ends 12 cycles off, matching a build with a
periodic tick. A late restart delays one edge but not the ones after it.

## 8. Stack overflow

MPU region 7 is a 32-byte no-access block at the bottom of the running task's stack.
PendSV moves it with one write to MPU_RBAR. The default memory map applies elsewhere
(PRIVDEFENA).

A push into the guard raises MemManage. Its handler runs on the main stack, so it
works although the task stack is full. If the *hardware's* exception stacking hits
the guard, MMFAR is not valid, and MSTKERR in CFSR identifies the case.

## Questions to be able to answer

1. Why does PendSV need the lowest interrupt priority? What breaks if SysTick is lower?
2. Why must `port_exit()` end with an ISB?
3. Why is EXC_RETURN saved per task?
4. What happens if an interrupt with priority 0x10 calls `rk_sem_give()`?
5. Why does SVC start the first task, and why is SVC's priority 0?
6. A holds M1 and M2, with waiters at 15 (M1) and 20 (M2). A unlocks M2. A's priority?
7. Why is a woken queue receiver never in a race for its item?
8. Why does WFI wake with PRIMASK set, and why is that needed here?
9. Why is `a < b` wrong for comparing ticks?
10. Which operations are not O(1), and what bounds them?

## Exercises

Each has a natural place in the test suite.

1. Event flags: wait for any or all of a set of bits.
2. `rk_task_set_priority()`. Which existing function does most of the work?
3. A timing wheel in place of the sorted timeout list.
4. Unprivileged tasks, with kernel calls through SVC.
