#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Rotate Hyprland's screen and touch input with the phone.

A client of iio-sensor-proxy's D-Bus API (net.hadess.SensorProxy, served on
cheetah by omamobile-sensor-proxy): it claims the accelerometer and, on every
AccelerometerOrientation change, sets the monitor's and the touchscreen's
transform through hyprctl, the way iio-hyprland does (normal 0, left-up 1,
bottom-up 2, right-up 3).

Debounce and cooldown: a new valid orientation must hold steady for
SETTLE_SECONDS (0.40 s) before committing, and consecutive rotations are
separated by at least COOLDOWN_SECONDS (0.75 s). Returning to the currently
applied orientation or receiving ``undefined`` (flat) cancels a pending commit
immediately. No debounce timer runs while idle.

Rotation lock: while $XDG_STATE_HOME/omamobile/rotation-lock exists, the
accelerometer is released, any pending rotation is cancelled, and the screen
stays as it is; removing the file applies the current orientation again (the
quick-settings tile can toggle it).

The lock screen stays portrait: while the shell is locked (omarchy-shell
lock isLocked) the screen is held at transform 0 immediately and the phone's
orientation is remembered; it is applied when the shell unlocks. Locking in
landscape turns the screen back to portrait for the same reason. The shell's
lock state is polled once a second only while the screen is not in plain
portrait or an orientation is waiting.

  omamobile-autorotate [--monitor NAME] [--dry-run]
"""
import argparse
import json
import math
import os
import re
import signal
import subprocess
import sys
import time

import gi
gi.require_version('Gio', '2.0')
gi.require_version('GLibUnix', '2.0')
from gi.repository import Gio, GLib, GLibUnix  # noqa: E402

NAME = 'net.hadess.SensorProxy'
PATH = '/net/hadess/SensorProxy'
TRANSFORMS = {'normal': 0, 'left-up': 1, 'bottom-up': 2, 'right-up': 3}
SETTLE_SECONDS = 0.40
COOLDOWN_SECONDS = 0.75


def _env_seconds(name, default):
    raw = os.environ.get(name)
    if raw is None or raw == '':
        return default
    try:
        value = float(raw)
    except ValueError:
        return default
    if not math.isfinite(value) or value < 0.0:
        return default
    return value


def _to_transform(orientation):
    if isinstance(orientation, int) and not isinstance(orientation, bool):
        return orientation if orientation in TRANSFORMS.values() else None
    return TRANSFORMS.get(orientation)


def log(msg):
    print(f'omamobile-autorotate: {msg}', file=sys.stderr, flush=True)


def lock_path():
    state = os.environ.get('XDG_STATE_HOME') or os.path.expanduser('~/.local/state')
    return os.path.join(state, 'omamobile', 'rotation-lock')


def hyprctl(*args):
    return subprocess.run(['hyprctl', *args], capture_output=True, text=True)


def shell_locked(dry_run=False):
    """True while Omarchy's lock screen is up (the test sets OMAMOBILE_TEST_LOCKED)."""
    if dry_run:
        return os.environ.get('OMAMOBILE_TEST_LOCKED') == '1'
    try:
        r = subprocess.run(['omarchy-shell', 'lock', 'isLocked'], capture_output=True, text=True, timeout=5)
    except (OSError, subprocess.TimeoutExpired):
        return False
    return r.stdout.strip() == 'true'


def current_mode(m):
    """The monitor's current mode token (without 'Hz') so rotation keeps the active refresh rate."""
    try:
        w, h = int(m['width']), int(m['height'])
        hz = float(m['refreshRate'])
    except (KeyError, ValueError, TypeError):
        return None
    for wanted in (f'{w}x{h}', f'{h}x{w}'):
        for mode in m.get('availableModes', []):
            size, _, rate = mode.partition('@')
            rate = rate.removesuffix('Hz')
            try:
                ok = size == wanted and abs(float(rate) - hz) < 0.5
            except ValueError:
                continue
            if ok and re.fullmatch(r'\d{1,5}x\d{1,5}@\d{1,4}(\.\d{1,6})?', size + '@' + rate):
                return size + '@' + rate
    return f'{w}x{h}@{hz:.3f}' if 0 < w < 100000 and 0 < h < 100000 and 0 < hz < 10000 else None


def monitor(name=None):
    """(name, scale, mode) of the given monitor, or of the first one."""
    try:
        mons = json.loads(hyprctl('-j', 'monitors').stdout or '[]')
    except json.JSONDecodeError:
        mons = []
    for m in mons:
        if name is None or m.get('name') == name:
            return m.get('name'), m.get('scale', 1.0), current_mode(m)
    return None, None, None


def apply(transform, name=None, dry_run=False):
    mon, scale, mode = (name or 'DSI-1', 1.0, 'preferred') if dry_run else monitor(name)
    if mon is None:
        log('no monitor')
        return
    mode = mode or 'preferred'
    lua = (f'hl.monitor({{ output = "{mon}", mode = "{mode}", position = "auto", '
           f'scale = {scale:g}, transform = {transform} }}); '
           f'hl.config({{ input = {{ touchdevice = {{ transform = {transform}, output = "{mon}" }} }} }})')
    if dry_run:
        log(f'would run: hyprctl eval {lua!r}')
        return
    r = hyprctl('eval', lua)
    if r.returncode != 0 or 'error' in (r.stdout + r.stderr).lower():
        # Older Hyprland: the keyword interface
        hyprctl('keyword', 'monitor', f'{mon},{mode},auto,{scale:g},transform,{transform}')
        hyprctl('keyword', 'input:touchdevice:transform', str(transform))
        hyprctl('keyword', 'input:touchdevice:output', mon)
    log(f'{mon}: transform {transform}')


class RotationDebouncer:
    """Settle debounce, post-apply cooldown, and flat/undefined cancellation."""

    def __init__(self, settle=SETTLE_SECONDS, cooldown=COOLDOWN_SECONDS, now=time.monotonic):
        self.settle = max(0.0, float(settle))
        self.cooldown = max(0.0, float(cooldown))
        self._now = now
        self.pending = None
        self.pending_due = None
        self.last_apply_at = None

    def cancel(self):
        self.pending = None
        self.pending_due = None

    def due_in(self, now=None):
        if self.pending is None:
            return None
        now = self._now() if now is None else now
        return max(0.0, self.pending_due - now)

    def feed(self, orientation, current, now=None):
        """Queue a candidate orientation relative to ``current``.

        Returns delay in seconds until due, or None if idle/cancelled.
        """
        t = _to_transform(orientation)
        if t is None or t == current:
            self.cancel()
            return None
        now = self._now() if now is None else now
        if t == self.pending:
            return max(0.0, self.pending_due - now)
        self.pending = t
        cooldown_until = (self.last_apply_at + self.cooldown) if self.last_apply_at is not None else now
        self.pending_due = max(now + self.settle, cooldown_until)
        return max(0.0, self.pending_due - now)

    def poll(self, now=None):
        """Return (target, None) when due, (None, remaining) while waiting, or (None, None)."""
        if self.pending is None:
            return None, None
        now = self._now() if now is None else now
        remaining = self.pending_due - now
        if remaining > 1e-9:
            return None, remaining
        target = self.pending
        self.cancel()
        self.last_apply_at = now
        return target, None

    def note_applied(self, now=None):
        """Record an immediate apply so subsequent changes honor cooldown."""
        self.cancel()
        self.last_apply_at = self._now() if now is None else now


class Rotator:
    def __init__(self, args, *, _connect=True, debouncer=None):
        self.args = args
        self.claimed = False
        self.current = None
        self.wanted = None      # the phone's orientation, applied once the shell unlocks
        self.lock_poll = 0      # GLib source id of the lock poll, 0 while idle
        self.debounce_poll = 0  # GLib source id of the debounce timer, 0 while idle
        self.debouncer = debouncer or RotationDebouncer(
            settle=_env_seconds('OMAMOBILE_AUTOROTATE_SETTLE', SETTLE_SECONDS),
            cooldown=_env_seconds('OMAMOBILE_AUTOROTATE_COOLDOWN', COOLDOWN_SECONDS),
        )
        if not _connect:
            self.bus = None
            return
        self.bus = Gio.bus_get_sync(Gio.BusType.SESSION if args.session else Gio.BusType.SYSTEM, None)
        self.bus.signal_subscribe(NAME, 'org.freedesktop.DBus.Properties', 'PropertiesChanged',
                                  PATH, None, Gio.DBusSignalFlags.NONE, self._changed)
        Gio.bus_watch_name_on_connection(self.bus, NAME, Gio.BusNameWatcherFlags.NONE,
                                         self._appeared, self._vanished)
        lock = Gio.File.new_for_path(lock_path())
        self.lock_monitor = lock.monitor_file(Gio.FileMonitorFlags.NONE, None)
        self.lock_monitor.connect('changed', lambda *a: self._update_claim())

    def _call(self, method):
        try:
            self.bus.call_sync(NAME, PATH, NAME, method, None, None,
                               Gio.DBusCallFlags.NONE, 5000, None)
            return True
        except GLib.Error as e:
            log(f'{method}: {e.message}')
            return False

    def _prop(self, prop):
        try:
            v = self.bus.call_sync(NAME, PATH, 'org.freedesktop.DBus.Properties', 'Get',
                                   GLib.Variant('(ss)', (NAME, prop)), GLib.VariantType.new('(v)'),
                                   Gio.DBusCallFlags.NONE, 5000, None)
            return v.unpack()[0]
        except GLib.Error:
            return None

    def _appeared(self, conn, name, owner):
        if not self._prop('HasAccelerometer'):
            log('the sensor proxy has no accelerometer')
            return
        self._update_claim()

    def _vanished(self, conn, name):
        self.claimed = False
        self._cancel_debounce()

    def _update_claim(self):
        locked = os.path.exists(lock_path())
        if locked:
            self._cancel_debounce()
            if self.claimed:
                self.claimed = not self._call('ReleaseAccelerometer')
                log('rotation locked')
        elif not self.claimed:
            self.claimed = self._call('ClaimAccelerometer')
            if self.claimed:
                self._rotate(self._prop('AccelerometerOrientation'))

    def _changed(self, conn, sender, path, iface, signal_name, params):
        _iface, changed, _ = params.unpack()
        if 'AccelerometerOrientation' in changed and self.claimed:
            self._rotate(changed['AccelerometerOrientation'])

    def _cancel_debounce(self):
        self.debouncer.cancel()
        if self.debounce_poll:
            GLib.source_remove(self.debounce_poll)
            self.debounce_poll = 0

    def _arm_debounce(self, delay):
        if self.debounce_poll:
            GLib.source_remove(self.debounce_poll)
        ms = max(1, math.ceil(delay * 1000 - 1e-6)) if delay > 0.0 else 0
        self.debounce_poll = GLib.timeout_add(ms, self._debounce_tick)

    def _debounce_tick(self):
        self.debounce_poll = 0
        if shell_locked(self.args.dry_run):
            target = self.debouncer.pending
            self.debouncer.cancel()
            if target is not None:
                self.wanted = target
            if self.current != 0:
                log('portrait while locked')
                self._apply(0)
            self._poll_lock()
            return False
        target, remaining = self.debouncer.poll()
        if remaining is not None:
            self._arm_debounce(remaining)
            return False
        if target is not None:
            self.wanted = target
            self._apply(target)
            if target != 0:
                self._poll_lock()
            elif self.lock_poll:
                GLib.source_remove(self.lock_poll)
                self.lock_poll = 0
        return False

    def _rotate(self, orientation):
        t = _to_transform(orientation)
        if t is None:
            self._cancel_debounce()
            return
        if shell_locked(self.args.dry_run):
            self._cancel_debounce()
            self.wanted = t
            if self.current != 0:
                log('portrait while locked')
                self._apply(0)
            self._poll_lock()
            return
        prev_pending = self.debouncer.pending
        delay = self.debouncer.feed(t, self.current)
        if delay is None:
            self._cancel_debounce()
            return
        if t != prev_pending or not self.debounce_poll:
            self._arm_debounce(delay)

    def _apply(self, t):
        if t == self.current:
            return
        self.current = t
        self.debouncer.note_applied()
        apply(t, self.args.monitor, self.args.dry_run)

    def _poll_lock(self):
        if not self.lock_poll:
            self.lock_poll = GLib.timeout_add_seconds(1, self._lock_tick)

    def _lock_tick(self):
        locked = shell_locked(self.args.dry_run)
        if locked:
            self._cancel_debounce()
            if self.current != 0:
                log('portrait while locked')
                self._apply(0)
        elif self.debouncer.pending is None and self.wanted is not None and self.wanted != self.current:
            self._apply(self.wanted)
        if locked or (self.wanted or 0) != 0 or (self.current or 0) != 0:
            return True
        self.lock_poll = 0
        return False


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--monitor', help='the output to rotate (default: the first one)')
    ap.add_argument('--dry-run', action='store_true', help='log the hyprctl calls instead of making them')
    ap.add_argument('--session', action='store_true', help='use the session bus (testing)')
    a = ap.parse_args(argv)
    Rotator(a)
    loop = GLib.MainLoop()
    GLibUnix.signal_add(GLib.PRIORITY_DEFAULT, signal.SIGTERM, loop.quit)
    GLibUnix.signal_add(GLib.PRIORITY_DEFAULT, signal.SIGINT, loop.quit)
    loop.run()
    return 0


if __name__ == '__main__':
    sys.exit(main())
