#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Tests for bin/omamobile-idle-hz: mode discovery, state transitions,
inhibitors (Stay awake, locked screen, dark display), SIGTERM restoration,
keyword fallback, and a reusable voluntary_ctxt_switches idle-wakeup
regression check."""

import importlib.machinery
import importlib.util
import json
import os
import signal
import stat
import struct
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "bin", "omamobile-idle-hz")
failures = 0


def check(name, condition, detail=""):
    global failures
    suffix = "" if condition else "  # " + str(detail)
    print("%s - idle-hz: %s%s" % ("ok" if condition else "not ok", name, suffix), flush=True)
    if not condition:
        failures += 1


loader = importlib.machinery.SourceFileLoader("idle_hz", TOOL)
spec = importlib.util.spec_from_loader("idle_hz", loader)
mod = importlib.util.module_from_spec(spec)
loader.exec_module(mod)


def read_voluntary_ctxt_switches(pid):
    """Read voluntary_ctxt_switches from /proc/<pid>/status."""
    with open(f"/proc/{pid}/status") as fh:
        for line in fh:
            if line.startswith("voluntary_ctxt_switches:"):
                return int(line.split(":", 1)[1].strip())
    raise RuntimeError(f"voluntary_ctxt_switches missing in /proc/{pid}/status")


def measure_idle_wakeups(pid, window_s=1.5):
    """Measure voluntary_ctxt_switches accrued by `pid` over `window_s` seconds."""
    before = read_voluntary_ctxt_switches(pid)
    time.sleep(window_s)
    after = read_voluntary_ctxt_switches(pid)
    return after - before


def pack_event(type_, code, value, t=10.0):
    sec = int(t)
    usec = int((t - sec) * 1_000_000)
    return mod.EVENT.pack(sec, usec, type_, code, value)


def make_monitor(name="DSI-1", width=1080, height=2400, x=0, y=0,
                 scale=2.5, transform=1, refresh=120.0, dpms=True,
                 disabled=False, focused=True, modes=None):
    if modes is None:
        modes = [f"{width}x{height}@120.00Hz", f"{width}x{height}@60.00Hz"]
    return {
        "name": name,
        "width": width,
        "height": height,
        "x": x,
        "y": y,
        "scale": scale,
        "transform": transform,
        "refreshRate": refresh,
        "dpmsStatus": dpms,
        "disabled": disabled,
        "focused": focused,
        "availableModes": modes,
    }


def make_input_device(root, n, props, keys, abs_):
    d = os.path.join(root, f"class/input/event{n}/device")
    os.makedirs(os.path.join(d, "capabilities"), exist_ok=True)
    for rel, val in (("properties", props), ("capabilities/key", keys), ("capabilities/abs", abs_)):
        with open(os.path.join(d, rel), "w") as fh:
            fh.write(val + "\n")


def bits_hex(*bits):
    v = 0
    for b in bits:
        v |= 1 << b
    words = []
    while v:
        words.append("%x" % (v & ((1 << mod.LONG_BITS) - 1)))
        v >>= mod.LONG_BITS
    return " ".join(reversed(words)) or "0"


# ----------------------------------------------------------------- unit tests

check("default idle timeout is 5.0 s", mod.DEFAULT_IDLE_SECONDS == 5.0, mod.DEFAULT_IDLE_SECONDS)
check("EVIOCSMASK matches _IOW('E', 0x93, struct input_mask)", mod.EVIOCSMASK == 0x40104593, hex(mod.EVIOCSMASK))
check("mask_bytes encodes EV_SYN|EV_KEY|EV_ABS",
      struct.unpack("L", mod.mask_bytes((1 << mod.EV_SYN) | (1 << mod.EV_KEY) | (1 << mod.EV_ABS)))[0]
      == ((1 << mod.EV_SYN) | (1 << mod.EV_KEY) | (1 << mod.EV_ABS)))

m_single = mod.parse_monitor(make_monitor(refresh=60.0, modes=["1080x2400@60.00Hz"]))
check("single-rate panel is not multi-rate",
      m_single is not None and not m_single.is_multi_rate and m_single.active_hz == 60.0, m_single)

m_multi = mod.parse_monitor(make_monitor(scale=2.5, transform=1))
check("multi-rate 120/60 discovers active=120, idle=60 and preserves geometry",
      m_multi is not None and m_multi.is_multi_rate
      and m_multi.active_hz == 120.0 and m_multi.idle_hz == 60.0
      and m_multi.scale == 2.5 and m_multi.transform == 1,
      m_multi)

m_floor = mod.parse_monitor(make_monitor(
    modes=["1080x2400@120.00Hz", "1080x2400@90.00Hz", "1080x2400@60.00Hz", "1080x2400@24.00Hz"]
))
check("rates below 30 Hz are ignored for idle_hz",
      m_floor is not None and m_floor.active_hz == 120.0 and m_floor.idle_hz == 60.0, m_floor)

m_diff_res = mod.parse_monitor(make_monitor(
    modes=["1080x2400@120.00Hz", "720x1600@60.00Hz"]
))
check("modes at other resolutions are ignored",
      m_diff_res is not None and not m_diff_res.is_multi_rate, m_diff_res)

m_near = mod.parse_monitor(make_monitor(
    refresh=60.0, modes=["1080x2400@60.00Hz", "1080x2400@59.94Hz"]
))
check("near-identical rates (< 1 Hz apart) count as single-rate",
      m_near is not None and not m_near.is_multi_rate, m_near)

picked = mod.select_monitor([
    make_monitor(name="HDMI-A-1", focused=True),
    make_monitor(name="DSI-1", focused=False),
])
check("built-in DSI monitor is preferred over external HDMI",
      picked is not None and picked["name"] == "DSI-1", picked)

check("unsafe monitor name is rejected",
      mod.parse_monitor(make_monitor(name='DSI-1"; os.execute("x")')) is None)
check("out-of-range transform is rejected",
      mod.parse_monitor(make_monitor(transform=9)) is None)

lua_rule = mod.monitor_lua(m_multi, 60.0)
check("Lua monitor rule preserves resolution, position, scale and transform",
      lua_rule == 'hl.monitor({ output = "DSI-1", mode = "1080x2400@60", position = "0x0", scale = 2.5, transform = 1 })',
      lua_rule)

kw_rule = mod.monitor_keyword(m_multi, 60.0)
check("keyword fallback preserves resolution, position, scale and transform",
      kw_rule == "DSI-1,1080x2400@60,0x0,2.5,transform,1",
      kw_rule)

with tempfile.TemporaryDirectory() as sysfs:
    mt = bits_hex(mod.ABS_MT_POSITION_X, 0x36)
    make_input_device(sysfs, 0, "0", bits_hex(116), "0")
    make_input_device(sysfs, 2, "1", bits_hex(mod.BTN_TOUCH), mt)
    make_input_device(sysfs, 9, "2", bits_hex(mod.BTN_TOUCH), mt)
    check("touchscreen finder selects direct multi-touch event node",
          mod.find_touchscreen(sysfs) == "/dev/input/event9", mod.find_touchscreen(sysfs))


# ----------------------------------------------------------- harness helpers

def write_executable(path, content):
    with open(path, "w") as fh:
        fh.write(content)
    os.chmod(path, os.stat(path).st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)


def setup_env(root, monitors_list, locked=False, fail_eval=False, dpms_sysfs="On"):
    fake_bin = os.path.join(root, "bin")
    fake_sys = os.path.join(root, "sys")
    fake_home = os.path.join(root, "home")
    os.makedirs(fake_bin, exist_ok=True)
    os.makedirs(os.path.join(fake_sys, "class/drm/card0-DSI-1"), exist_ok=True)
    os.makedirs(os.path.join(fake_home, ".local/state/omarchy/indicators"), exist_ok=True)

    with open(os.path.join(fake_sys, "class/drm/card0-DSI-1/dpms"), "w") as fh:
        fh.write(dpms_sysfs + "\n")

    monitors_file = os.path.join(root, "monitors.json")
    with open(monitors_file, "w") as fh:
        json.dump(monitors_list, fh)

    log_file = os.path.join(root, "hyprctl.log")
    locked_file = os.path.join(root, "locked")
    with open(locked_file, "w") as fh:
        fh.write("true\n" if locked else "false\n")

    write_executable(
        os.path.join(fake_bin, "hyprctl"),
        "#!/bin/bash\n"
        f"LOG={json.dumps(log_file)}\n"
        f"MONS={json.dumps(monitors_file)}\n"
        f"FAIL_EVAL={'1' if fail_eval else '0'}\n"
        'if [[ "$1" == "-j" && "$2" == "monitors" ]] || [[ "$1" == "monitors" && "$2" == "-j" ]]; then\n'
        '  cat "$MONS"\n'
        '  exit 0\n'
        'fi\n'
        'printf "%s\\n" "$*" >> "$LOG"\n'
        'if [[ "$1" == "eval" && "$FAIL_EVAL" == "1" ]]; then\n'
        '  echo "error: eval unsupported" >&2\n'
        '  exit 1\n'
        'fi\n'
        'echo "ok"\n'
    )

    write_executable(
        os.path.join(fake_bin, "omarchy-shell"),
        "#!/bin/bash\n"
        f"LOCKED={json.dumps(locked_file)}\n"
        'if [[ "$1" == "lock" && "$2" == "isLocked" ]]; then\n'
        '  cat "$LOCKED"\n'
        '  exit 0\n'
        'fi\n'
        'exit 0\n'
    )

    fifo = os.path.join(root, "touch.fifo")
    os.mkfifo(fifo)

    env = os.environ.copy()
    env["PATH"] = fake_bin + ":/usr/local/bin:/usr/bin:/bin"
    env["HOME"] = fake_home
    env["XDG_STATE_HOME"] = os.path.join(fake_home, ".local/state")
    env["OMAMOBILE_IDLE_HZ_SYSFS"] = fake_sys
    env["OMAMOBILE_IDLE_HZ_TOUCH_DEV"] = fifo
    env["OMAMOBILE_IDLE_HZ_SECONDS"] = "0.25"
    stay_awake = os.path.join(fake_home, ".local/state/omarchy/indicators/stay-awake")
    return env, fifo, log_file, stay_awake, locked_file, monitors_file


def read_log(log_file):
    if not os.path.exists(log_file):
        return []
    with open(log_file) as fh:
        return [line.strip() for line in fh if line.strip()]


def wait_for(predicate, timeout=3.0, step=0.02):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        val = predicate()
        if val:
            return val
        time.sleep(step)
    return predicate()


# ------------------------------------------------ integration: single-rate exit

with tempfile.TemporaryDirectory() as root:
    env, _, log_file, _, _, _ = setup_env(
        root, [make_monitor(refresh=60.0, modes=["1080x2400@60.00Hz"])]
    )
    t0 = time.monotonic()
    r = subprocess.run([sys.executable, "-B", TOOL], env=env, capture_output=True, text=True, timeout=5)
    elapsed = time.monotonic() - t0
    check("single-rate panel exits 0 immediately with no modeset",
          r.returncode == 0 and elapsed < 2.0 and read_log(log_file) == [],
          f"rc={r.returncode} elapsed={elapsed:.2f}s log={read_log(log_file)}")


# -------------- integration: transitions, geometry, wakeups (<=2), touch, SIGTERM

with tempfile.TemporaryDirectory() as root:
    env, fifo, log_file, _, _, _ = setup_env(
        root, [make_monitor(scale=2.5, transform=1, x=0, y=0, refresh=120.0)]
    )
    # Open FIFO read-write in parent so the daemon's O_RDONLY open does not block
    # and does not see EOF while we keep the write end open.
    fifo_fd = os.open(fifo, os.O_RDWR | os.O_NONBLOCK)
    proc = subprocess.Popen([sys.executable, "-B", TOOL], env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        dropped = wait_for(lambda: any("1080x2400@60" in line for line in read_log(log_file)), timeout=3.0)
        lines = read_log(log_file)
        check("idle timeout drops refresh rate to 60 Hz preserving scale and transform",
              dropped and any('mode = "1080x2400@60"' in l and 'position = "0x0"' in l and 'scale = 2.5' in l and 'transform = 1' in l for l in lines),
              lines)

        # Let the daemon enter blocking poll() cleanly before measuring wakeups.
        time.sleep(0.1)
        wakeups = measure_idle_wakeups(proc.pid, window_s=1.5)
        check("parked in idle_hz incurs <= 2 voluntary_ctxt_switches over 1.5 s quiet window",
              wakeups <= 2, f"voluntary_ctxt_switches delta={wakeups}")

        # Inject a touch event -> must immediately restore 120 Hz.
        count_before = len(read_log(log_file))
        os.write(fifo_fd, pack_event(mod.EV_KEY, mod.BTN_TOUCH, 1) + pack_event(mod.EV_SYN, 0, 0))
        t_touch = time.monotonic()
        restored = wait_for(
            lambda: any("1080x2400@120" in line for line in read_log(log_file)[count_before:]),
            timeout=2.0,
        )
        wake_ms = (time.monotonic() - t_touch) * 1000.0
        after_touch = read_log(log_file)[count_before:]
        check("touch event immediately restores 120 Hz preserving scale and transform",
              restored and wake_ms < 1000.0
              and any('mode = "1080x2400@120"' in l and 'scale = 2.5' in l and 'transform = 1' in l for l in after_touch),
              f"wake_ms={wake_ms:.1f} lines={after_touch}")

        # Wait for it to drop to 60 Hz again, then SIGTERM must restore 120 Hz cleanly.
        count_before_idle2 = len(read_log(log_file))
        dropped2 = wait_for(
            lambda: any("1080x2400@60" in line for line in read_log(log_file)[count_before_idle2:]),
            timeout=3.0,
        )
        check("returns to 60 Hz after second idle window", dropped2, read_log(log_file)[count_before_idle2:])

        count_before_term = len(read_log(log_file))
        proc.send_signal(signal.SIGTERM)
        rc = proc.wait(timeout=3.0)
        after_term = read_log(log_file)[count_before_term:]
        check("SIGTERM while parked in idle_hz restores 120 Hz and exits 0",
              rc == 0 and any("1080x2400@120" in line for line in after_term),
              f"rc={rc} lines={after_term}")
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        os.close(fifo_fd)


# ----------------------------------------- integration: Stay awake inhibitor

with tempfile.TemporaryDirectory() as root:
    env, fifo, log_file, stay_awake, _, _ = setup_env(root, [make_monitor(refresh=120.0)])
    with open(stay_awake, "w") as fh:
        fh.write("1\n")
    fifo_fd = os.open(fifo, os.O_RDWR | os.O_NONBLOCK)
    proc = subprocess.Popen([sys.executable, "-B", TOOL], env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        time.sleep(0.75)
        check("Stay awake inhibitor holds 120 Hz",
              read_log(log_file) == [], read_log(log_file))

        os.unlink(stay_awake)
        dropped = wait_for(lambda: any("1080x2400@60" in line for line in read_log(log_file)), timeout=2.0)
        check("clearing Stay awake allows drop to 60 Hz", dropped, read_log(log_file))

        proc.send_signal(signal.SIGTERM)
        rc = proc.wait(timeout=3.0)
        check("Stay awake scenario exits cleanly on SIGTERM", rc == 0, rc)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        os.close(fifo_fd)


# ---------------------------------- integration: locked & dark screen inhibitors

with tempfile.TemporaryDirectory() as root:
    env, fifo, log_file, _, _, _ = setup_env(root, [make_monitor(refresh=120.0)], locked=True)
    fifo_fd = os.open(fifo, os.O_RDWR | os.O_NONBLOCK)
    proc = subprocess.Popen([sys.executable, "-B", TOOL], env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        time.sleep(0.75)
        check("locked screen holds 120 Hz", read_log(log_file) == [], read_log(log_file))
        proc.send_signal(signal.SIGTERM)
        proc.wait(timeout=3.0)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        os.close(fifo_fd)

with tempfile.TemporaryDirectory() as root:
    env, fifo, log_file, _, _, _ = setup_env(root, [make_monitor(refresh=120.0, dpms=False)], dpms_sysfs="Off")
    fifo_fd = os.open(fifo, os.O_RDWR | os.O_NONBLOCK)
    proc = subprocess.Popen([sys.executable, "-B", TOOL], env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        time.sleep(0.75)
        check("dark display (dpms off) does not modeset", read_log(log_file) == [], read_log(log_file))
        proc.send_signal(signal.SIGTERM)
        proc.wait(timeout=3.0)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        os.close(fifo_fd)


# -------------------------------- integration: hyprctl keyword monitor fallback

with tempfile.TemporaryDirectory() as root:
    env, fifo, log_file, _, _, _ = setup_env(
        root, [make_monitor(scale=2.5, transform=1, refresh=120.0)], fail_eval=True
    )
    fifo_fd = os.open(fifo, os.O_RDWR | os.O_NONBLOCK)
    proc = subprocess.Popen([sys.executable, "-B", TOOL], env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        dropped = wait_for(
            lambda: any("keyword monitor DSI-1,1080x2400@60,0x0,2.5,transform,1" == line for line in read_log(log_file)),
            timeout=3.0,
        )
        check("falls back to hyprctl keyword monitor when Lua eval fails", dropped, read_log(log_file))
        proc.send_signal(signal.SIGTERM)
        rc = proc.wait(timeout=3.0)
        check("keyword fallback restores 120 Hz on SIGTERM",
              rc == 0 and any("keyword monitor DSI-1,1080x2400@120,0x0,2.5,transform,1" == line for line in read_log(log_file)),
              f"rc={rc} log={read_log(log_file)}")
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        os.close(fifo_fd)


sys.exit(1 if failures else 0)
