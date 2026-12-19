#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Replay a rescue, first B, repeated B and damaged consoles without a device."""
import os
from pathlib import Path
import subprocess
import tempfile
import zlib

TAG = os.getenv("RETAIN_TEST_TAG", "a" * 32)
PREFIX = "[   37.100000][    T1] "
INV = "grizzly-stock-inventory: "
EXEC = "grizzly-composer-exec: "
BOOT = "grizzly-retain: boot " + TAG + " "


def console(lines):
    return "".join(PREFIX + row + "\n" for row in lines).encode()


def exercise(binary):
    def run(data, expected):
        p = subprocess.run([binary], input=data, capture_output=True, timeout=10)
        assert p.returncode == expected, (expected, p.returncode, p.stderr[:100])
        if expected != 2:
            assert not p.stdout
        return p.stdout

    rescue = console([INV + x for x in (
        "stock Grizzly slot B verified", "NV read-only guard complete parents=5 targets=9",
        "NV restricted reader acknowledged completion speed=high-speed state=configured",
        "NV restricted reader closed, requesting warm return")])
    run(rescue, 0)
    for bad in (b"", rescue + rescue, rescue[:-10], rescue.replace(b"targets=9", b"targets=8"),
                rescue + b"\0", b"X" * (2 * 1024 * 1024 + 1), rescue + console([BOOT + "b"*32])):
        run(bad, 1)
    source = "b" * 32
    rows = [BOOT + source, "private unrelated data", EXEC + "Binder profile intact"]
    for name in ("directory", "property_info", "properties_serial"):
        rows += [EXEC + f"properties pid1 {name} dev=2 ino=44 mode=0700 uid=0 gid=0",
                 EXEC + f"properties pid1 context {name}=u:object_r:properties_device:s0"]
    for pid, service in enumerate(("pixel.graphics.allocator-aidl", "vendor.hwcomposer-3"), 100):
        rows.append(f"init: ... started service '{service}' has pid {pid}")
        for event in ("prop_stat rc=0", "prop_dir dev=2 ino=44 mode=0700 uid=0 gid=0",
                      "prop_access rc=-1", "prop_contexts rc=0", "prop_init rc=-1",
                      "sm_wait_enter"):
            rows.append(EXEC + f"Binder tid={pid} mono=50.100000 {event}")
    rows += [EXEC + f"{name} hits=1 written=1 reported=1 complete=1"
             for name in ("Binder", "BinderRetry")]
    first = console(rows)
    result = run(first, 2)
    assert b"private" not in result and result.count(b"prop_dir ") == 2
    lines = [line.removeprefix("<6>") for line in result.decode().splitlines()]
    assert lines[0] == "grizzly-retain: source " + source
    crc = zlib.crc32((source + "\0").encode())
    for i, line in enumerate(lines[1:-1]):
        start = f"grizzly-retain: row {i} "
        assert line.startswith(start)
        crc = zlib.crc32((line[len(start):] + "\0").encode(), crc)
    assert lines[-1] == f"grizzly-retain: end {len(lines)-2} {crc:08x}"
    repeat = console([BOOT + "c"*32] + lines)
    assert len(repeat) <= 8192 and run(repeat, 2) == result
    for bad in (first.replace(TAG.encode(), b"d"*32), console(rows[:-1]),
                console(rows + [rows[-1]]), console(rows + [rows[0]]),
                first.replace(b"prop_dir ", b"prop_dir bad "),
                first.replace(b"mode=0700", b"mode=0700 private"),
                repeat.replace(b"mode=0700", b"mode=0711"), repeat[:-6],
                repeat.replace(b"row 0 ", b"row 9 "), repeat + console(lines),
                console([BOOT + source]), console(rows + [rows[-3]]*60)):
        run(bad, 1)
    print("Rescue, property relay, identity, CRC, repeated boots and rejection cases passed")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        binary = os.getenv("RETAIN_TEST_BINARY")
        if not binary:
            binary = Path(tmp) / "retain"
            subprocess.run(["cc", "-Wall", "-Wextra", "-Werror", "-DRETAIN_REPLAY",
                            f'-DRETAIN_TRIAL="{TAG}"', Path(__file__).with_name("stock-composer-retain.c"),
                            "-o", binary], check=True)
        exercise(binary)
