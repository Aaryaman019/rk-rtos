#!/usr/bin/env python3
"""Runs the test images in QEMU and checks their output and exit status."""
import subprocess
import sys

QEMU = ["qemu-system-arm", "-M", "mps2-an386", "-nographic", "-monitor", "none",
        "-serial", "stdio", "-semihosting-config", "enable=on,target=native",
        # Virtual time follows the instruction count. Runs are reproducible,
        # except test_main_wfi, which executes real WFI instructions.
        "-icount", "shift=5"]

# image, expected exit status, text that must appear
CASES = [
    ("build/test_main.elf", 0, "17/17 tests passed"),
    ("build/test_main_ticked.elf", 0, "17/17 tests passed"),
    ("build/test_main_wfi.elf", 0, "17/17 tests passed"),
    ("build/test_overflow.elf", 2, "PANIC: stack overflow, task=victim"),
]

failed = 0
for image, status, text in CASES:
    print(f"--- {image}")
    try:
        r = subprocess.run(QEMU + ["-kernel", image], stdin=subprocess.DEVNULL,
                           capture_output=True, text=True, timeout=120)
        out, code = r.stdout + r.stderr, r.returncode
    except subprocess.TimeoutExpired as e:
        out, code = (e.stdout or b"").decode(errors="replace"), "timeout"
    print(out.strip())
    ok = code == status and text in out
    print(f"=> {'PASS' if ok else 'FAIL'} (exit {code})\n")
    failed += not ok
sys.exit(1 if failed else 0)
