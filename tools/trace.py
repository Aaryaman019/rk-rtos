#!/usr/bin/env python3
"""Decodes scheduler traces from the UART log on stdin.

Draws an ASCII timeline per trace. With --json PREFIX it also writes
PREFIX-1.json, PREFIX-2.json, ... to open in https://ui.perfetto.dev.
"""
import argparse
import json
import sys


def timeline(events, hz, width=72):
    """events: (timestamp, code, task, arg)"""
    end = events[-1][0]
    if not end:
        return
    names = []
    for _, _, name, _ in events:
        if name not in names:
            names.append(name)
    busy = {n: [0.0] * width for n in names}
    ready = {n: [False] * width for n in names}
    cell = end / width

    def cover(name, a, b):
        for i in range(int(a / cell), min(width - 1, int(b / cell)) + 1):
            busy[name][i] += max(0, min(b, (i + 1) * cell) - max(a, i * cell)) / cell

    running, since = None, 0
    for ts, code, name, _ in events + [(end, "S", None, 0)]:
        if code == "S":
            if running:
                cover(running, since, ts)
            running, since = name, ts

    print(f"  0 ms{'':{width - 8}}{end / hz * 1000:.1f} ms")
    for n in sorted(names):
        print(f"  {n:>8} |" + "".join("#" if b > 0.5 else "." if b > 0 else " "
                                     for b in busy[n]) + "|")


def perfetto(events, hz):
    us = 1e6 / hz
    tids = {}
    out = []

    def tid(name):
        if name not in tids:
            tids[name] = len(tids) + 1
            out.append({"ph": "M", "name": "thread_name", "pid": 1, "tid": tids[name],
                        "args": {"name": name}})
        return tids[name]

    running, since = None, 0
    for ts, code, name, arg in events + [(events[-1][0], "S", None, 0)]:
        if code == "S":
            if running:
                out.append({"ph": "X", "name": running, "pid": 1, "tid": tid(running),
                            "ts": since * us, "dur": (ts - since) * us})
            running, since = name, ts
        else:
            label = {"B": "block", "W": "wake", "P": f"priority -> {arg}"}[code]
            out.append({"ph": "i", "s": "t", "name": label, "pid": 1, "tid": tid(name),
                        "ts": ts * us})
    return {"traceEvents": out}


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--json", metavar="PREFIX")
    args = ap.parse_args()
    events, hz, count = None, 0, 0
    for line in sys.stdin:
        line = line.rstrip()
        if line.startswith("TRACE-BEGIN"):
            events, hz = [], int(line.split()[1])
        elif line == "TRACE-END":
            count += 1
            timeline(events, hz)
            if args.json:
                with open(f"{args.json}-{count}.json", "w") as f:
                    json.dump(perfetto(events, hz), f)
            events = None
        elif events is not None:
            ts, code, name, arg = line.split()
            events.append((int(ts), code, name, int(arg)))
        else:
            print(line)


if __name__ == "__main__":
    main()
