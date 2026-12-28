# RK

A preemptive RTOS kernel for ARM Cortex-M4F, written from scratch in C and
assembly. It runs in QEMU, so no board is needed.

- 31 task priorities plus idle, O(1) task selection (bitmap + CLZ), round-robin among equals
- PendSV context switch with lazy FPU stacking
- Mutexes with transitive priority inheritance and deadlock detection
- Counting semaphores and message queues with timeouts, callable from interrupts
- Tickless idle whose timing error does not accumulate
- MPU guard region under the running task's stack
- Critical sections use BASEPRI, so higher-priority interrupts are never delayed
- No heap: every object is allocated by the application

The kernel and port are about 5.4 KB of code at `-O2`, self-check included.

## Build and run

On Ubuntu, or Windows with WSL2:

    sudo apt install make python3 gcc-arm-none-eabi libnewlib-arm-none-eabi qemu-system-arm gdb-multiarch
    make test     # build and run all test images
    make demo     # priority inversion, traced
    make debug    # start the test image halted, waiting for GDB on :1234

## Demo

`low` holds a mutex that `high` needs, while `mid` hogs the CPU without using it.
Output of `make demo` (`#` = running most of that column, `.` = briefly):

    == without priority inheritance ==
      0 ms                                                                50.1 ms
       control |.                                                            .         .|
          high |. .                                                                    .|
           low |####.                                                        .##########|
           mid |.   ##########################################################          |
    high waited 48169 us for the mutex

    == with priority inheritance ==
      0 ms                                                                50.1 ms
       control |.             .                                                        .|
          high |. .           .                                                         |
           low |##############.                                                        .|
           mid |.             .#########################################################|
    high waited 8129 us for the mutex

The demo also writes `build/trace-1.json` and `build/trace-2.json`, which open in
https://ui.perfetto.dev.

## Example

```c
static rk_task_t blink;
static rk_sem_t  button;
RK_STACK(blink_stack, 512);

static void blink_main(void *arg)
{
    for (;;)
        if (rk_sem_take(&button, RK_MS(500)) == RK_OK)
            handle_press();          /* the button ISR calls rk_sem_give() */
        else
            toggle_led();
}

int main(void)
{
    rk_init();
    rk_sem_init(&button, 0, 1);
    rk_task_create(&blink, "blink", blink_main, NULL, 5, blink_stack, sizeof blink_stack);
    rk_start();
}
```

## Tests

`make test` runs four images in QEMU:

| Image | Checks |
|---|---|
| `test_main` | 17 tests with tickless idle. Tick count starts just below 2^32, so it wraps during the run |
| `test_main_ticked` | the same tests with a periodic tick |
| `test_main_wfi` | the same tests executing real WFI, without the drift bounds |
| `test_overflow` | a task that overflows its stack is stopped and named |

The first two sleep by polling for a pending exception instead of executing WFI,
because QEMU's virtual clock is not exact across WFI. The stress test calls
`rk_check()`, which walks every kernel structure and verifies its invariants.

## Limits

- Tested in QEMU only, never on hardware. QEMU is not cycle-accurate, so no
  context switch or interrupt latency figures are given.
- Tasks run privileged. The MPU catches stack overflow but does not isolate tasks.
- The guard is 32 bytes. A function with a large local array can jump over it.
- Tasks cannot be suspended or killed, and mutexes are not recursive.
- Queue copies and mutex chain walks run with kernel interrupts masked.

## Layout

    include/          public API and configuration
    kernel/           portable kernel
    arch/cortex-m4f/  context switch, SysTick, MPU, faults
    bsp/mps2-an386/   startup, linker script, UART, timers for the QEMU board
    demo/ tests/ tools/
    docs/INTERNALS.md how it works, and why

To move to another Cortex-M4F, write a new `bsp/` directory: vector table, linker
script, `rk_timestamp()` and `rk_panic()`. Then set `RK_CPU_HZ`. The timestamp must
run at the CPU clock and keep counting during WFI, so use a 32-bit timer: DWT
CYCCNT stops in sleep on many parts.
