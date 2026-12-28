CROSS   ?= arm-none-eabi-
CC      := $(CROSS)gcc
PYTHON  ?= python3
B       := build

ARCHFLAGS := -mcpu=cortex-m4 -mthumb -mfloat-abi=hard -mfpu=fpv4-sp-d16
CFLAGS    := $(ARCHFLAGS) -std=gnu11 -O2 -g3 -Wall -Wextra -Wshadow -Wconversion \
             -Wno-sign-conversion -ffunction-sections -fdata-sections -fno-common \
             -fomit-frame-pointer -Iinclude -Iarch/cortex-m4f -Ibsp/mps2-an386
LDFLAGS   := $(ARCHFLAGS) -nostartfiles --specs=nano.specs -Wl,--gc-sections \
             -T bsp/mps2-an386/link.ld

KERNEL := $(wildcard kernel/*.c) arch/cortex-m4f/port.c arch/cortex-m4f/port_asm.S
BSP    := bsp/mps2-an386/bsp.c bsp/mps2-an386/startup.c
DEPS   := $(wildcard include/*.h kernel/*.h arch/*/*.h bsp/*/*.h) Makefile bsp/mps2-an386/link.ld

QEMU := qemu-system-arm -M mps2-an386 -nographic -monitor none -serial stdio \
        -semihosting-config enable=on,target=native -icount shift=5

IMAGES := $(B)/demo.elf $(B)/test_main.elf $(B)/test_main_ticked.elf $(B)/test_main_wfi.elf \
          $(B)/test_overflow.elf

TESTDEF := -DRK_INITIAL_TICK=0xFFFFF000u

all: $(IMAGES)

# The configuration differs per image, so each one is compiled in one step.
$(B)/demo.elf:             SRC = demo/inversion.c
$(B)/demo.elf:             DEF = -DRK_TRACE_EVENTS=256
$(B)/test_main.elf:        SRC = tests/test_main.c
$(B)/test_main.elf:        DEF = $(TESTDEF) -DRK_WFI_POLL=1
$(B)/test_main_ticked.elf: SRC = tests/test_main.c
$(B)/test_main_ticked.elf: DEF = $(TESTDEF) -DRK_WFI_POLL=1 -DRK_TICKLESS=0
$(B)/test_main_wfi.elf:    SRC = tests/test_main.c
$(B)/test_main_wfi.elf:    DEF = $(TESTDEF)
$(B)/test_overflow.elf:    SRC = tests/test_overflow.c
$(B)/test_overflow.elf:    DEF = -Wno-infinite-recursion

$(B)/%.elf: $(KERNEL) $(BSP) $(DEPS) $(wildcard demo/*.c tests/*.c)
	@mkdir -p $(B)
	$(CC) $(CFLAGS) $(DEF) $(SRC) $(KERNEL) $(BSP) $(LDFLAGS) -o $@

test: all
	$(PYTHON) tests/run.py

demo: $(B)/demo.elf
	$(QEMU) -kernel $< | tee $(B)/demo.log | $(PYTHON) tools/trace.py --json $(B)/trace

# Then, in another terminal:
#   gdb-multiarch build/test_main.elf -ex 'target remote :1234'
debug: $(B)/test_main.elf
	$(QEMU) -kernel $< -S -gdb tcp::1234

size: $(B)/demo.elf
	@for f in $(wildcard kernel/*.c) arch/cortex-m4f/port.c arch/cortex-m4f/port_asm.S; do \
	  $(CC) $(CFLAGS) -c $$f -o $(B)/$$(basename $$f).o; done
	@$(CROSS)size -t $(B)/*.o

clean:
	rm -rf $(B)

.PHONY: all test demo debug size clean
