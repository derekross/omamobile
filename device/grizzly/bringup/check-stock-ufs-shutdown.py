#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare private D1 SYSTEM_LAST_KMSG dumps without printing raw logs."""
import argparse
from pathlib import Path
import re


HEADER = re.compile(rb"^20\d\d-\d\d-\d\d [^\n]* SYSTEM_LAST_KMSG \([^\n]*\)\r?\n", re.M)
TOKEN = re.compile(rb"\btrial=([0-9a-f]{32})\b")
BATCH = re.compile(rb"UFS69 (\d+) (live|data|end|tail) (\d+) trial=[0-9a-f]{32} (.+)")


def records(data):
    entries = HEADER.split(data)[1:]
    if not entries:
        raise ValueError("missing DropBox entries")
    return entries


def clock_timing(rows):
    # The transport may fail before the driver consumes a firmware reply.
    # Require exactly one transaction so concurrent callers cannot be joined.
    events = []
    leaf = None
    irqs = []
    sent = None
    previous = 0
    closed = False
    for row in rows:
        match = re.fullmatch(rb"(\d+)\.(\d{6})/\d+ (\w+) (.*)", row)
        if not match:
            raise ValueError("malformed shutdown row")
        sec, us, name, body = match.groups()
        now = int(sec) * 1000000 + int(us)
        if now < previous:
            raise ValueError("non-monotonic shutdown rows")
        previous = now
        if name == b"tracing_mark_write":
            leaf = body
        if name == b"uic_sent" and b"arg1=0xd0850000" in body:
            if sent is not None:
                raise ValueError("duplicate DME send")
            sent = now
        if name == b"irq_handler_entry" and sent is not None:
            if body != leaf:
                raise ValueError("unexpected UFS IRQ")
            irqs.append(now)
        if name == b"wl_end":
            closed = True
        if not closed and (name == b"device_off" or name.startswith(b"clk_")):
            events.append((name, now, body))
    if sent is None or not irqs or not re.fullmatch(rb"irq=[1-9]\d*", leaf or b""):
        raise ValueError("missing DME send or leaf IRQ")
    names = [name for name, _, _ in events]
    if names[:3] != [b"device_off", b"clk_request", b"clk_transport"] or events[0][1] < sent:
        raise ValueError("missing or ambiguous device-off clock request")
    flags = re.fullmatch(rb"active=1 flags=0x([0-9a-fA-F]+)", events[0][2])
    if not flags or not int(flags[1], 16) & 8:
        raise ValueError("device-off clock path not confirmed")
    prefix = rb"lpcm=8 id=0 op=1 "
    if not re.fullmatch(prefix + rb"cmd=0x0*1000802 arg1=0x0*1", events[1][2]):
        raise ValueError("expected GPIO reference clock disable")

    def status(index):
        result = re.fullmatch(prefix + rb"ret=(-?\d+)", events[index][2])
        if not result:
            raise ValueError("unmatched clock status")
        return int(result[1])

    rc = status(2)
    if names[3:] != ([] if rc < 0 else [b"clk_reply"]):
        raise ValueError("missing, duplicate or unexpected firmware reply")
    reply = "unavailable" if rc < 0 else str(status(3))
    times = " ".join(f"{name.decode()}_us={t-sent}" for name, t, _ in events)
    return (f"{leaf.decode()} irq_us={','.join(str(t-sent) for t in irqs)} "
            f"{times} transport={rc} firmware={reply}")


def check(before, after):
    known = set(TOKEN.findall(before))
    records(before)
    candidates = []
    for entry in records(after):
        lines = [line for line in entry.splitlines() if
                 b"UFS69 " in line or b"grizzly-reset: trial=" in line or
                 (b"timed warm return requested" in line and b"trial=" in line)]
        if not lines:
            continue
        ids = set(TOKEN.findall(b"\n".join(lines)))
        if not ids or any(len(TOKEN.findall(line)) != 1 for line in lines):
            if entry not in before:
                raise ValueError("missing or malformed trial ID")
            continue
        if ids <= known:
            continue
        if len(ids) != 1:
            raise ValueError("mixed trial IDs")
        candidates.append((entry, lines))
    if len(candidates) != 1:
        raise ValueError(f"expected one new trial, found {len(candidates)}")
    entry, lines = candidates[0]
    seq = count = 0
    rows = []
    ended = False
    for line in lines:
        if b"UFS69 " not in line:
            continue
        match = BATCH.search(line)
        if not match:
            raise ValueError("incomplete or malformed collector stream")
        number, state, total, body = match.groups()
        seq += 1
        count += body.count(b"|")
        if (int(number) != seq or seq > 9 or int(total) != count or
                not body.endswith(b"|") or (seq == 1) != (state == b"live") or
                ended != (state == b"tail")):
            raise ValueError("collector sequence, boundary or row count mismatch")
        rows.extend(body.split(b"|")[:-1])
        if state == b"end":
            if b" wl_end idle=" not in body.split(b"|")[-2]:
                raise ValueError("missing checked shutdown boundary")
            ended = True
    if not ended:
        raise ValueError("no checked shutdown boundary")
    if any(b"reboot_returned=" in line or b"wait_errno=" in line for line in lines):
        raise ValueError("timer reported a wait or reboot error")
    if (sum(b"pre_shutdown mode=warm" in line for line in lines) != 1 or
            sum(b"timed warm return requested deadline_s=120 outer_binds_verified=0" in line
                for line in lines) != 1):
        raise ValueError("warm policy or 120-second request unconfirmed")
    return (f"fresh batches={seq} rows={count} {clock_timing(rows)} "
            f"arm_seen={b'armed deadline_s=120 clock=boottime' in entry} "
            f"restart_seen={b'reboot: Restarting system' in entry} "
            f"context_saved={b'gcdd: context saved' in entry} "
            f"truncated={b'[[TRUNCATED]]' in entry}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path)
    parser.add_argument("after", type=Path)
    args = parser.parse_args()
    try:
        print(check(args.before.read_bytes(), args.after.read_bytes()))
    except ValueError as exc:
        parser.exit(1, f"inconclusive: {exc}\n")
