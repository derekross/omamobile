#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Tests for bin/omamobile-doubletap: the double-tap detector against
synthetic event streams, and the touchscreen found by its capabilities in a
fake /sys (a direct multi-touch device, whatever its name)."""

import array
import ctypes
import errno
import importlib.machinery
import importlib.util
import os
import select
import sys
import tempfile
import threading

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "bin", "omamobile-doubletap")
failures = 0


def check(name, condition, detail=""):
    global failures
    print("%s - doubletap: %s%s" % ("ok" if condition else "not ok", name, "" if condition else "  # " + str(detail)))
    if not condition:
        failures += 1


loader = importlib.machinery.SourceFileLoader("doubletap", TOOL)
spec = importlib.util.spec_from_loader("doubletap", loader)
dt = importlib.util.module_from_spec(spec)
loader.exec_module(dt)


def tap(t, x, y, length=0.08):
    """A tap's events as a touchscreen with pointer emulation sends them."""
    return [(t, dt.EV_ABS, dt.ABS_MT_POSITION_X, x), (t, dt.EV_ABS, dt.ABS_MT_POSITION_Y, y),
            (t, dt.EV_KEY, dt.BTN_TOUCH, 1), (t + length, dt.EV_KEY, dt.BTN_TOUCH, 0)]


def wakes(*taps):
    d = dt.DoubleTap(150)
    events = [e for group in taps for e in group]
    return sum(1 for e in events if d.feed(*e))


check("two quick taps in one place wake", wakes(tap(10.0, 500, 1000), tap(10.25, 520, 1010)) == 1)
check("a single tap doesn't", wakes(tap(10.0, 500, 1000)) == 0)
check("taps further apart than 400 ms don't", wakes(tap(10.0, 500, 1000), tap(10.6, 500, 1000)) == 0)
check("taps far apart on the screen don't", wakes(tap(10.0, 100, 1000), tap(10.2, 700, 1000)) == 0)
check("a long press then a tap doesn't", wakes(tap(10.0, 500, 1000, length=0.6), tap(10.7, 500, 1000)) == 0)
check("a tap then a long press doesn't", wakes(tap(10.0, 500, 1000), tap(10.2, 500, 1000, length=0.6)) == 0)
check("three quick taps wake once", wakes(tap(10.0, 500, 1000), tap(10.2, 500, 1000), tap(10.4, 500, 1000)) == 1)
check("four quick taps wake twice", wakes(*(tap(10.0 + 0.2 * i, 500, 1000) for i in range(4))) == 2)
check("a swipe doesn't count as a tap", wakes(tap(10.0, 500, 1000, length=0.5), tap(10.6, 500, 1000)) == 0)

check("bitmask reads sysfs words, most significant first",
      dt.bitmask("1 0") == 1 << dt.LONG_BITS and dt.has(dt.bitmask("400 0 0 0 0"), 10 + 4 * dt.LONG_BITS))


def device(root, n, name, props, keys, abs_):
    d = os.path.join(root, "class/input/event%d/device" % n)
    os.makedirs(d + "/capabilities")
    for f, v in (("name", name), ("properties", props), ("capabilities/key", keys), ("capabilities/abs", abs_)):
        with open(os.path.join(d, f), "w") as fh:
            fh.write(v + "\n")


def keys_with(*bits):
    v = 0
    for b in bits:
        v |= 1 << b
    words = []
    while v:
        words.append("%x" % (v & ((1 << dt.LONG_BITS) - 1)))
        v >>= dt.LONG_BITS
    return " ".join(reversed(words)) or "0"


with tempfile.TemporaryDirectory() as root:
    check("no input devices: none", dt.find_touchscreen(root) is None)
    mt = keys_with(dt.ABS_MT_POSITION_X, dt.ABS_MT_POSITION_Y)
    # The power key, a touchpad (multi-touch but not direct), then the
    # touchscreen at event10 (sorted by number, not as text).
    device(root, 0, "gpio-keys", "0", keys_with(116), "0")
    device(root, 2, "touchpad", "1", keys_with(dt.BTN_TOUCH), mt)
    device(root, 10, "any_touch_driver", "2", keys_with(dt.BTN_TOUCH), mt)
    device(root, 11, "second_screen", "2", keys_with(dt.BTN_TOUCH), mt)
    check("the first direct multi-touch device, by number, whatever its name",
          dt.find_touchscreen(root) == "/dev/input/event10", dt.find_touchscreen(root))

with tempfile.TemporaryDirectory() as root:
    device(root, 3, "pen", "2", keys_with(dt.BTN_TOUCH), keys_with(0, 1))
    check("a direct device without multi-touch isn't taken", dt.find_touchscreen(root) is None)


class FakeProximity(dt.Proximity):
    """The sensor proxy's answers, without a bus: has, near, or raises."""

    def __init__(self, has=True, near=False, absent=False):
        super().__init__()
        self.has, self.is_near, self.absent, self.calls = has, near, absent, []

    def _call(self, iface, method, args=None):
        self.calls.append(method)
        if self.absent:
            raise OSError("no net.hadess.SensorProxy")
        return (None,)

    def _get(self, prop):
        if self.absent:
            raise OSError("no net.hadess.SensorProxy")
        return {"HasProximity": self.has, "ProximityNear": self.is_near}[prop]


dt.FRESH = 0   # no wait for the first reading in the tests
p = FakeProximity(near=True)
p.claim()
check("near with a sensor that reads near", p.near() is True)
p.claim()
check("one claim however many touches", p.calls == ["ClaimProximity"], p.calls)
p.release()
check("release ends the claim", p.calls[-1] == "ReleaseProximity" and p.claimed_at is None, p.calls)
p = FakeProximity(near=False)
p.claim()
check("far with a sensor that reads far", p.near() is False)
p = FakeProximity(has=False, near=True)
p.claim()
check("no sensor (HasProximity false): no claim, reads far", p.calls == [] and p.near() is False, p.calls)
p = FakeProximity(absent=True)
p.claim()
check("no sensor proxy: reads far", p.claimed_at is None and p.near() is False)
p.release()

with tempfile.TemporaryDirectory() as root:
    check("no DSI connector: counts as dark", dt.screen_dark(root) is True)
    os.makedirs(root + "/class/drm/card0-DSI-1")
    with open(root + "/class/drm/card0-DSI-1/dpms", "w") as fh:
        fh.write("On\n")
    check("a lit DSI panel isn't dark", dt.screen_dark(root) is False)
    with open(root + "/class/drm/card0-DSI-1/dpms", "w") as fh:
        fh.write("Off\n")
    check("a DSI panel with DPMS off is dark", dt.screen_dark(root) is True)

# The dark-and-unlocked lock only where the screen's state can be told: with
# a DSI connector, not on a machine without one (screen_dark() reads it as
# dark there, for the proximity claim alone).
with tempfile.TemporaryDirectory() as sysfs:
    check("no DSI connector: the dark lock is off", not dt.has_dsi(sysfs))
    os.makedirs(sysfs + "/class/drm/card0-DSI-1")
    open(sysfs + "/class/drm/card0-DSI-1/dpms", "w").write("On\n")
    check("a DSI connector: the dark lock is on", dt.has_dsi(sysfs))
    check("its DPMS On reads lit", not dt.screen_dark(sysfs))
    open(sysfs + "/class/drm/card0-DSI-1/dpms", "w").write("Off\n")
    check("its DPMS Off reads dark", dt.screen_dark(sysfs))
    paths = dt.dsi_dpms_paths(sysfs)
    check("cached paths: DPMS Off reads dark", dt.screen_dark(paths=paths) is True)
    open(sysfs + "/class/drm/card0-DSI-1/dpms", "w").write("On\n")
    check("cached paths: DPMS On reads lit", dt.screen_dark(paths=paths) is False)
    check("cached paths: empty list reads dark", dt.screen_dark(paths=[]) is True)

check("poll_timeout: dark without proximity claim uses idle poll",
      dt.poll_timeout(True, False) == dt.DARK_IDLE_POLL)
check("poll_timeout: dark with proximity claim uses fast poll",
      dt.poll_timeout(True, True) == dt.DARK_POLL)
check("poll_timeout: lit screen uses fast poll",
      dt.poll_timeout(False, False) == dt.DARK_POLL and dt.poll_timeout(False, True) == dt.DARK_POLL)

# DoubleTap.reset() clears any half-completed tap across screen transitions.
d = dt.DoubleTap(150)
for e in tap(10.0, 500, 1000):
    d.feed(*e)
d.reset()
check("DoubleTap.reset clears prior tap", not any(d.feed(*e) for e in tap(10.2, 500, 1000)))

# set_event_mask() packs EVIOCSMASK for EV_SYN (0 when lit, EV_KEY|EV_ABS when dark)
# and ignores OSError (e.g. ENOTTY on pipes / older kernels).
mask_calls = []
orig_ioctl = dt.fcntl.ioctl
try:
    def fake_ioctl(fd, req, arg):
        ev_type, codes_size, codes_ptr = dt.INPUT_MASK.unpack(arg)
        word = ctypes.c_ulong.from_address(codes_ptr).value
        mask_calls.append((fd, req, ev_type, codes_size, word))
        return 0
    dt.fcntl.ioctl = fake_ioctl
    ok_off = dt.set_event_mask(99, False)
    ok_on = dt.set_event_mask(99, True)
    expected_size = array.array("L").itemsize
    expected_on = (1 << dt.EV_KEY) | (1 << dt.EV_ABS)
    check("set_event_mask(False) masks all event types via EVIOCSMASK",
          ok_off is True and mask_calls[0] == (99, dt.EVIOCSMASK, dt.EV_SYN, expected_size, 0),
          mask_calls)
    check("set_event_mask(True) enables EV_KEY and EV_ABS via EVIOCSMASK",
          ok_on is True and mask_calls[1] == (99, dt.EVIOCSMASK, dt.EV_SYN, expected_size, expected_on),
          mask_calls)

    def fail_ioctl(fd, req, arg):
        raise OSError(errno.ENOTTY, "not a typewriter")
    dt.fcntl.ioctl = fail_ioctl
    check("set_event_mask ignores OSError on non-evdev fds", dt.set_event_mask(99, False) is False)
finally:
    dt.fcntl.ioctl = orig_ioctl


def pack_events(events):
    return b"".join(
        dt.EVENT.pack(int(t), int(round((t - int(t)) * 1e6)), typ, code, val)
        for t, typ, code, val in events
    )


# drain_events() discards queued events without blocking and reports EOF.
rfd, wfd = os.pipe()
try:
    os.write(wfd, pack_events(tap(1.0, 100, 200)))
    drained = dt.drain_events(rfd)
    empty = not select.select([rfd], [], [], 0)[0]
    check("drain_events discards buffered events without blocking", drained is True and empty)
    os.close(wfd)
    wfd = -1
    check("drain_events returns False on EOF", dt.drain_events(rfd) is False)
finally:
    os.close(rfd)
    if wfd >= 0:
        os.close(wfd)


def run_watch_scenario(initial_dpms, use_dsi=True):
    """Run watch() in a background thread against a pipe and temp DPMS file."""
    tmp = tempfile.TemporaryDirectory()
    dpms_file = os.path.join(tmp.name, "dpms")
    if use_dsi:
        with open(dpms_file, "w") as fh:
            fh.write(initial_dpms + "\n")
    dpms_paths = [dpms_file] if use_dsi else []
    rfd, wfd = os.pipe()
    prox = FakeProximity(has=True, near=False)

    state = {
        "select_calls": [],
        "reads": 0,
        "wakes": 0,
        "locks": 0,
        "masks": [],
        "select_ev": threading.Event(),
        "lit_select_ev": threading.Event(),
        "dark_select_ev": threading.Event(),
        "wake_ev": threading.Event(),
        "lock_ev": threading.Event(),
        "read_ev": threading.Event(),
    }
    lock = threading.Lock()
    orig = (dt.DARK_POLL, dt.DARK_IDLE_POLL, dt.RELEASE_AFTER,
            dt.select.select, dt.os.read, dt.wake, dt.lock_dark_unlocked, dt.set_event_mask)
    real_select = select.select
    real_read = os.read

    def spy_select(rlist, wlist, xlist, timeout=None):
        with lock:
            state["select_calls"].append(list(rlist))
            state["select_ev"].set()
            if not rlist:
                state["lit_select_ev"].set()
            else:
                state["dark_select_ev"].set()
        return real_select(rlist, wlist, xlist, timeout)

    def spy_read(fd, n):
        data = real_read(fd, n)
        if fd == rfd and data:
            with lock:
                state["reads"] += 1
                state["read_ev"].set()
        return data

    def spy_wake():
        with lock:
            state["wakes"] += 1
            state["wake_ev"].set()

    def spy_lock():
        with lock:
            state["locks"] += 1
            state["lock_ev"].set()

    def spy_mask(fd, enabled):
        with lock:
            state["masks"].append(enabled)
        return True

    dt.DARK_POLL = 0.01
    dt.DARK_IDLE_POLL = 0.05
    dt.RELEASE_AFTER = 0.05
    dt.select.select = spy_select
    dt.os.read = spy_read
    dt.wake = spy_wake
    dt.lock_dark_unlocked = spy_lock
    dt.set_event_mask = spy_mask

    def set_dpms(val):
        with open(dpms_file, "w") as fh:
            fh.write(val + "\n")

    def cleanup(thread):
        if use_dsi:
            set_dpms("Off")
        try:
            os.close(wfd)
        except OSError:
            pass
        thread.join(timeout=2.0)
        (dt.DARK_POLL, dt.DARK_IDLE_POLL, dt.RELEASE_AFTER,
         dt.select.select, dt.os.read, dt.wake, dt.lock_dark_unlocked, dt.set_event_mask) = orig
        tmp.cleanup()

    thread = threading.Thread(target=dt.watch, args=(rfd, prox, dpms_paths), daemon=True)
    thread.start()
    return thread, wfd, prox, state, lock, set_dpms, cleanup


# Scenario 1: lit screen causes zero evdev reads/wakeups; going dark drains
# stale events, locks, re-arms for the first dark double-tap, honours proximity
# pocket guard, and disarms again when lit.
thread, wfd, prox, st, st_lock, set_dpms, cleanup = run_watch_scenario("On")
try:
    check("lit start: enters detached select() without fd", st["lit_select_ev"].wait(1.0))
    # Flood 200 ABS touch frames + a complete double tap while screen is lit.
    lit_burst = [(10.0 + i * 0.004, dt.EV_ABS, dt.ABS_MT_POSITION_X, 500 + (i % 10)) for i in range(200)]
    lit_burst += tap(11.0, 500, 1000) + tap(11.2, 505, 1005)
    os.write(wfd, pack_events(lit_burst))
    for _ in range(4):
        st["lit_select_ev"].clear()
        st["lit_select_ev"].wait(1.0)
    with st_lock:
        lit_reads = st["reads"]
        lit_fd_polls = [r for r in st["select_calls"] if r]
        lit_wakes = st["wakes"]
        lit_masks = list(st["masks"])
    check("lit screen: zero evdev reads under 200+ touch frames", lit_reads == 0, lit_reads)
    check("lit screen: fd never passed to select()", lit_fd_polls == [], lit_fd_polls)
    check("lit screen: no wake or proximity claim", lit_wakes == 0 and prox.calls == [], (lit_wakes, prox.calls))
    check("lit start: EVIOCSMASK disabled", lit_masks == [False], lit_masks)

    # Screen turns off: stale lit events drained, lock called, evdev re-armed.
    set_dpms("Off")
    check("lit->dark: lock_dark_unlocked called", st["lock_ev"].wait(1.0) and st["locks"] == 1)
    st["dark_select_ev"].clear()
    check("lit->dark: re-attaches fd to select()", st["dark_select_ev"].wait(1.0))
    with st_lock:
        after_dark_wakes = st["wakes"]
        after_dark_masks = list(st["masks"])
    check("lit->dark: stale lit double-tap was drained without waking",
          after_dark_wakes == 0 and prox.calls == [], (after_dark_wakes, prox.calls))
    check("lit->dark: EVIOCSMASK re-enabled", after_dark_masks == [False, True], after_dark_masks)

    # First real double-tap after screen-off wakes and claims proximity.
    os.write(wfd, pack_events(tap(20.0, 500, 1000) + tap(20.2, 510, 1005)))
    check("dark screen: first double-tap after screen-off wakes", st["wake_ev"].wait(1.0) and st["wakes"] == 1)
    check("dark screen: proximity claimed on first tap", prox.calls == ["ClaimProximity"], prox.calls)

    # Pocket guard: double-tap while proximity is near is ignored.
    prox.is_near = True
    st["read_ev"].clear()
    os.write(wfd, pack_events(tap(21.0, 500, 1000) + tap(21.2, 505, 1005)))
    st["read_ev"].wait(1.0)
    st["dark_select_ev"].clear()
    st["dark_select_ev"].wait(1.0)
    check("dark screen: proximity near suppresses double-tap wake", st["wakes"] == 1, st["wakes"])

    # Screen turns lit again: proximity released and fd detached again.
    st["lit_select_ev"].clear()
    set_dpms("On")
    check("dark->lit: detaches fd again", st["lit_select_ev"].wait(1.0))
    check("dark->lit: proximity claim released", prox.claimed_at is None and prox.calls[-1] == "ReleaseProximity", prox.calls)
    with st_lock:
        reads_before = st["reads"]
    os.write(wfd, pack_events(tap(30.0, 500, 1000) + tap(30.2, 500, 1000)))
    for _ in range(3):
        st["lit_select_ev"].clear()
        st["lit_select_ev"].wait(1.0)
    with st_lock:
        reads_after = st["reads"]
    check("dark->lit: zero evdev reads after re-entering lit state", reads_after == reads_before, (reads_before, reads_after))
finally:
    cleanup(thread)
check("scenario 1: watch exits cleanly on EOF", not thread.is_alive())

# Scenario 2: power-key wake while watch() is blocked in dark select([fd]).
thread, wfd, prox, st, st_lock, set_dpms, cleanup = run_watch_scenario("Off")
try:
    check("dark start: attaches fd to select()", st["dark_select_ev"].wait(1.0))
    # Display wakes externally (power key), then user immediately double-taps lit screen.
    st["lit_select_ev"].clear()
    set_dpms("On")
    os.write(wfd, pack_events(tap(40.0, 500, 1000) + tap(40.2, 500, 1000)))
    check("power-key wake: touch on newly lit screen disarms watch()", st["lit_select_ev"].wait(1.0))
    with st_lock:
        wakes = st["wakes"]
        reads_before = st["reads"]
    check("power-key wake: lit touch causes no wake or proximity claim", wakes == 0 and prox.calls == [], (wakes, prox.calls))
    os.write(wfd, pack_events(tap(41.0, 500, 1000) + tap(41.2, 500, 1000)))
    for _ in range(3):
        st["lit_select_ev"].clear()
        st["lit_select_ev"].wait(1.0)
    check("power-key wake: zero subsequent evdev reads while lit", st["reads"] == reads_before)
finally:
    cleanup(thread)
check("scenario 2: watch exits cleanly on EOF", not thread.is_alive())

# Scenario 3: no DSI connector (dpms_paths=[]) keeps watching fd continuously.
thread, wfd, prox, st, st_lock, set_dpms, cleanup = run_watch_scenario("On", use_dsi=False)
try:
    check("no DSI: attaches fd to select()", st["dark_select_ev"].wait(1.0))
    os.write(wfd, pack_events(tap(50.0, 500, 1000) + tap(50.2, 500, 1000)))
    check("no DSI: double-tap wakes without locking", st["wake_ev"].wait(1.0) and st["wakes"] == 1 and st["locks"] == 0)
finally:
    cleanup(thread)
check("scenario 3: watch exits cleanly on EOF", not thread.is_alive())

sys.exit(1 if failures else 0)
