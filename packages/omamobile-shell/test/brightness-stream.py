#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Unit tests for bin/omamobile-brightness-stream."""

import importlib.machinery
import importlib.util
import os
from pathlib import Path
import stat
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
BIN = HERE.parent / "bin" / "omamobile-brightness-stream"


def load_module():
    loader = importlib.machinery.SourceFileLoader("brightness_stream", str(BIN))
    spec = importlib.util.spec_from_loader("brightness_stream", loader)
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod


def make_backlight(root, name, max_val, kind=None, initial=100):
    dev = root / name
    dev.mkdir(parents=True)
    (dev / "max_brightness").write_text(f"{max_val}\n", encoding="ascii")
    (dev / "brightness").write_text(f"{initial}\n", encoding="ascii")
    if kind is not None:
        (dev / "type").write_text(f"{kind}\n", encoding="ascii")
    return dev


def test_device_priority(mod):
    with tempfile.TemporaryDirectory(prefix="bl-prio-") as tmp:
        base = Path(tmp)
        make_backlight(base, "z_raw", 4095, "raw")
        make_backlight(base, "b_platform", 1024, "platform")
        make_backlight(base, "c_invalid", 0, "firmware")
        # platform beats raw; zero-max firmware is skipped
        found = mod.find_backlight_device(str(base))
        assert found is not None and found[0] == "b_platform" and found[2] == 1024, found

        make_backlight(base, "m_firmware", 4095, "firmware")
        found = mod.find_backlight_device(str(base))
        assert found is not None and found[0] == "m_firmware" and found[2] == 4095, found


def test_mapping_and_parsing(mod):
    assert mod.percent_to_raw(0.0, 4095) == 1
    assert mod.percent_to_raw(-25.0, 4095) == 1
    assert mod.percent_to_raw(0.5, 4095) == 20
    assert mod.percent_to_raw(1.0, 4095) == 41
    assert mod.percent_to_raw(50.0, 4095) == 2048
    assert mod.percent_to_raw(50.25, 4095) == 2058
    assert mod.percent_to_raw(50.5, 4095) == 2068
    assert mod.percent_to_raw(100.0, 4095) == 4095
    assert mod.percent_to_raw(150.0, 4095) == 4095
    assert mod.percent_to_raw(0.0, 1) == 1

    assert mod.parse_percent("50.25\n") == 50.25
    assert mod.parse_percent(" 75.5% \n") == 75.5
    assert mod.parse_percent("") is None
    assert mod.parse_percent("nan") is None
    assert mod.parse_percent("inf") is None
    assert mod.parse_percent("nope") is None


def test_streaming_4095_oled():
    with tempfile.TemporaryDirectory(prefix="bl-stream-") as tmp:
        base = Path(tmp)
        dev = make_backlight(base, "panel0-backlight", 4095, "raw", initial=1000)
        bfile = dev / "brightness"
        env = os.environ.copy()
        env["OMAMOBILE_BACKLIGHT_DIR"] = str(base)
        env["OMAMOBILE_BACKLIGHT_NO_DBUS"] = "1"

        proc = subprocess.Popen(
            [sys.executable, "-B", str(BIN)],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            env=env,
        )
        try:
            cases = [
                ("50.00\n", "2048"),
                ("50.25\n", "2058"),
                ("50.50\n", "2068"),
                ("0.50\n", "20"),
                ("1.00\n", "41"),
                ("0\n", "1"),
                ("-12.5\n", "1"),
                ("not-a-number\n", "1"),
                ("nan\n", "1"),
                ("150.0\n", "4095"),
                ("100.00\n", "4095"),
            ]
            # Wait briefly after each flush by reading back until expected value
            # appears (stream processes each line immediately on readline()).
            import time
            for line, expected in cases:
                proc.stdin.write(line)
                proc.stdin.flush()
                deadline = time.monotonic() + 2.0
                got = None
                while time.monotonic() < deadline:
                    got = bfile.read_text(encoding="ascii").strip()
                    if got == expected:
                        break
                    time.sleep(0.005)
                assert got == expected, f"input {line!r}: expected {expected}, got {got}"
            proc.stdin.close()
            rc = proc.wait(timeout=3)
            assert rc == 0, f"expected clean exit 0 on EOF, got {rc}: {proc.stderr.read()}"
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()


def test_once_mode():
    with tempfile.TemporaryDirectory(prefix="bl-once-") as tmp:
        base = Path(tmp)
        dev = make_backlight(base, "panel", 4095, "raw", initial=500)
        env = os.environ.copy()
        env["OMAMOBILE_BACKLIGHT_DIR"] = str(base)
        env["OMAMOBILE_BACKLIGHT_NO_DBUS"] = "1"

        res = subprocess.run(
            [sys.executable, "-B", str(BIN), "--once", "33.33"],
            env=env,
            capture_output=True,
            text=True,
            timeout=5,
        )
        assert res.returncode == 0, res.stderr
        assert (dev / "brightness").read_text(encoding="ascii").strip() == "1365"

        bad = subprocess.run(
            [sys.executable, "-B", str(BIN), "--once", "bogus"],
            env=env,
            capture_output=True,
            text=True,
            timeout=5,
        )
        assert bad.returncode == 2


def test_fallback_to_brightnessctl():
    with tempfile.TemporaryDirectory(prefix="bl-fb-") as tmp:
        root = Path(tmp)
        fake_bin = root / "bin"
        fake_bin.mkdir()
        log = root / "bctl.log"
        stub = fake_bin / "brightnessctl"
        stub.write_text(
            f"#!/bin/sh\necho \"$*\" >> {str(log)!r}\nexit 0\n",
            encoding="ascii",
        )
        stub.chmod(0o755)

        env = os.environ.copy()
        env["PATH"] = f"{fake_bin}:{env.get('PATH', '')}"
        env["OMAMOBILE_BACKLIGHT_NO_DBUS"] = "1"

        # Case 1: absent/empty backlight directory (virtual/hosted backlight)
        empty_dir = root / "no-backlight"
        empty_dir.mkdir()
        env["OMAMOBILE_BACKLIGHT_DIR"] = str(empty_dir)
        res = subprocess.run(
            [sys.executable, "-B", str(BIN)],
            input="0\n0.2\n42.4\n42.3\n120\n",
            env=env,
            capture_output=True,
            text=True,
            timeout=5,
        )
        assert res.returncode == 0, res.stderr
        lines = log.read_text(encoding="ascii").strip().splitlines()
        assert lines == [
            "--class=backlight --quiet set 1%",
            "--class=backlight --quiet set 42%",
            "--class=backlight --quiet set 100%",
        ], lines

        # Case 2: unwritable sysfs file falls back cleanly to brightnessctl
        if os.geteuid() != 0:
            log.unlink()
            ro_dir = root / "ro-backlight"
            dev = make_backlight(ro_dir, "panel", 4095, "raw", initial=100)
            (dev / "brightness").chmod(stat.S_IRUSR | stat.S_IRGRP | stat.S_IROTH)
            env["OMAMOBILE_BACKLIGHT_DIR"] = str(ro_dir)
            try:
                res = subprocess.run(
                    [sys.executable, "-B", str(BIN), "--once", "65.0"],
                    env=env,
                    capture_output=True,
                    text=True,
                    timeout=5,
                )
                assert res.returncode == 0, res.stderr
                lines = log.read_text(encoding="ascii").strip().splitlines()
                assert lines == ["--class=backlight --quiet set 65%"], lines
            finally:
                (dev / "brightness").chmod(0o644)


def main():
    mod = load_module()
    test_device_priority(mod)
    print("ok - backlight device priority")
    test_mapping_and_parsing(mod)
    print("ok - float percentage mapping and parsing")
    test_streaming_4095_oled()
    print("ok - stdin streaming sub-percent resolution, clamping, and EOF exit on 4095-step OLED")
    test_once_mode()
    print("ok - --once mode")
    test_fallback_to_brightnessctl()
    print("ok - brightnessctl fallback when sysfs is absent or unwritable")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
