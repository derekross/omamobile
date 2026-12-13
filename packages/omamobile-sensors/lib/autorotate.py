#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Rotate Hyprland's screen and touch input with the phone.

A client of iio-sensor-proxy's D-Bus API (net.hadess.SensorProxy, served on
cheetah by omamobile-sensor-proxy): it claims the accelerometer and, on
AccelerometerOrientation changes, sets the monitor's and the touchscreen's
transform through hyprctl (normal 0, left-up 1, bottom-up 2, right-up 3).

Debounce and cooldown: a new valid orientation must hold steady for
SETTLE_SECONDS (0.4 s) before committing, and consecutive rotations are
separated by at least COOLDOWN_SECONDS (0.75 s). Returning to the currently
applied orientation or receiving ``undefined`` (flat) cancels a pending commit
immediately. No timer runs while idle.

Rotation lock: while $XDG_STATE_HOME/omamobile/rotation-lock exists, the
accelerometer is released, any pending rotation is cancelled, and the screen
stays as it is; removing the file applies the current orientation again (the
quick-settings tile can toggle it).

The lock screen stays portrait: while the shell is locked (omarchy-shell
lock isLocked) the screen is held at transform 0 and the phone's orientation
is remembered; it is applied when the shell unlocks. Locking in landscape
cancels any pending rotation and turns the screen back to portrait for the
same reason. The shell's lock state is polled once a second only while the
screen is not in plain portrait or an orientation is waiting.

  omamobile-autorotate [--monitor NAME] [--dry-run]
"""
import argparse
import json
import math
import os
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
SETTLE_SECONDS = 0.4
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


def monitor(name=None):
    """(name, scale) of the given monitor, or of the first one."""
    try:
        mons = json.loads(hyprctl('-j', 'monitors').stdout or '[]')
    except json.JSONDecodeError:
        mons = []
    for m in mons:
        if name is None or m.get('name') == name:
            return m.get('name'), m.get('scale', 1.0)
    return None, None


def apply(transform, name=None, dry_run=False):
    mon, scale = (name or 'DSI-1', 1.0) if dry_run else monitor(name)
    if mon is None:
        log('no monitor')
        return
    lua = (f'hl.monitor({{ output = "{mon}", mode = "preferred", position = "auto", '
           f'scale = {scale:g}, transform = {transform} }}); '
           f'hl.config({{ input = {{ touchdevice = {{ transform = {transform}, output = "{mon}" }} }} }})')
    if dry_run:
        log(f'would run: hyprctl eval {lua!r}')
        return
    r = hyprctl('eval', lua)
    if r.returncode != 0 or 'error' in (r.stdout + r.stderr).lower():
        # Older Hyprland: the keyword interface
        hyprctl('keyword', 'monitor', f'{mon},preferred,auto,{scale:g},transform,{transform}')
        hyprctl('keyword', 'input:touchdevice:transform', str(transform))
        hyprctl('keyword', 'input:touchdevice:output', mon)
    log(f'{mon}: transform {transform}')


class RotationDebouncer:
    """Settle debounce, post-apply cooldown, and flat/undefined cancellation.

    Pure monotonic-clock state machine with no timer or D-Bus side effects.
    A pending orientation commits only after holding steady for ``settle``
    seconds and at least ``cooldown`` seconds after the previous applied
    rotation. Returning to ``current`` or receiving ``undefined`` cancels the
    pending commit immediately.
    """

    def __init__(self, settle=SETTLE_SECONDS, cooldown=COOLDOWN_SECONDS, now=time.monotonic):
        self.settle = max(0.0, float(settle))
        self.cooldown = max(0.0, float(cooldown))
        self._now = now
        self.current = None        # last applied transform (0..3), or None
        self.pending = None        # candidate transform waiting to commit, or None
        self.pending_due = None    # monotonic deadline for pending, or None
        self.last_apply_at = None  # monotonic timestamp of last applied rotation

    @property
    def has_pending(self):
        return self.pending is not None

    def cancel(self):
        """Cancel any pending commit without changing the applied state."""
        self.pending = None
        self.pending_due = None

    def due_in(self, now=None):
        """Seconds until the pending commit is due, or None when idle."""
        if self.pending is None:
            return None
        if now is None:
            now = self._now()
        return max(0.0, self.pending_due - now)

    def feed(self, orientation, now=None):
        """Feed an orientation name (or transform 0..3) at monotonic time ``now``.

        Returns the delay in seconds until the pending commit becomes due
        (0.0 if ready immediately), or None if no commit is pending.
        """
        t = _to_transform(orientation)
        if t is None or t == self.current:
            self.cancel()
            return None
        if now is None:
            now = self._now()
        if t == self.pending:
            return max(0.0, self.pending_due - now)
        self.pending = t
        cooldown_until = (self.last_apply_at + self.cooldown) if self.last_apply_at is not None else now
        self.pending_due = max(now + self.settle, cooldown_until)
        return max(0.0, self.pending_due - now)

    def poll(self, now=None):
        """Commit the pending orientation if its deadline has been reached.

        Returns ``(transform, remaining)``:
        - ``(t, None)`` when ``t`` is now committed;
        - ``(None, remaining)`` when still waiting (``remaining > 0``);
        - ``(None, None)`` when idle.
        """
        if self.pending is None:
            return None, None
        if now is None:
            now = self._now()
        remaining = self.pending_due - now
        if remaining > 0.0:
            return None, remaining
        target = self.pending
        self.pending = None
        self.pending_due = None
        self.current = target
        self.last_apply_at = now
        return target, None

    def force_apply(self, transform, now=None):
        """Record an immediate apply (e.g. portrait on screen lock).

        Cancels any pending rotation. Returns True if ``transform`` differs
        from ``current``, False if it was already applied.
        """
        self.cancel()
        if transform == self.current:
            return False
        if now is None:
            now = self._now()
        self.current = transform
        self.last_apply_at = now
        return True


class RotationController:
    """Coordinate debounce, cooldown, lock-screen portrait, and timers."""

    def __init__(self, apply_fn, is_screen_locked, schedule_once, schedule_periodic,
                 cancel_timer, *, settle=SETTLE_SECONDS, cooldown=COOLDOWN_SECONDS,
                 now=time.monotonic, log_fn=log):
        self.apply_fn = apply_fn
        self.is_screen_locked = is_screen_locked
        self.schedule_once = schedule_once
        self.schedule_periodic = schedule_periodic
        self.cancel_timer = cancel_timer
        self.log_fn = log_fn
        self.debouncer = RotationDebouncer(settle=settle, cooldown=cooldown, now=now)
        self.wanted = None         # phone's orientation, applied once the shell unlocks
        self.debounce_timer = None
        self.lock_timer = None

    @property
    def current(self):
        return self.debouncer.current

    def cancel_pending(self):
        """Cancel any pending debounced rotation and disarm its timer."""
        self.debouncer.cancel()
        self._cancel_debounce_timer()

    def handle_orientation(self, orientation):
        """Handle an AccelerometerOrientation update (or initial value on claim)."""
        t = _to_transform(orientation)
        if t is None:
            self.cancel_pending()
            return
        if self.is_screen_locked():
            self.cancel_pending()
            self.wanted = t
            if self.debouncer.current != 0:
                self.log_fn('portrait while locked')
                self._apply_immediate(0)
            self._start_lock_poll()
            return
        prev_pending = self.debouncer.pending
        delay = self.debouncer.feed(t)
        if delay is None:
            self._cancel_debounce_timer()
            return
        if t != prev_pending or self.debounce_timer is None:
            self._arm_debounce(delay)

    def _apply_immediate(self, transform):
        self._cancel_debounce_timer()
        if self.debouncer.force_apply(transform):
            self.apply_fn(transform)

    def _arm_debounce(self, delay):
        self._cancel_debounce_timer()
        self.debounce_timer = self.schedule_once(delay, self._on_debounce_fire)

    def _cancel_debounce_timer(self):
        if self.debounce_timer is not None:
            handle = self.debounce_timer
            self.debounce_timer = None
            self.cancel_timer(handle)

    def _start_lock_poll(self):
        if self.lock_timer is None:
            self.lock_timer = self.schedule_periodic(1.0, self.poll_lock)

    def _stop_lock_poll(self):
        if self.lock_timer is not None:
            handle = self.lock_timer
            self.lock_timer = None
            self.cancel_timer(handle)

    def _on_debounce_fire(self):
        self.debounce_timer = None
        if self.is_screen_locked():
            target = self.debouncer.pending
            self.debouncer.cancel()
            if target is not None:
                self.wanted = target
            if self.debouncer.current != 0:
                self.log_fn('portrait while locked')
                self._apply_immediate(0)
            self._start_lock_poll()
            return False
        target, remaining = self.debouncer.poll()
        if remaining is not None:
            self._arm_debounce(remaining)
            return False
        if target is not None:
            self.wanted = target
            self.apply_fn(target)
            if target != 0:
                self._start_lock_poll()
            else:
                self._stop_lock_poll()
        return False

    def poll_lock(self):
        """Periodic check while rotated or locked; stops when idle in portrait."""
        locked = self.is_screen_locked()
        if locked:
            self.cancel_pending()
            if self.debouncer.current != 0:
                self.log_fn('portrait while locked')
                self._apply_immediate(0)
        elif not self.debouncer.has_pending and self.wanted is not None and self.wanted != self.debouncer.current:
            self._apply_immediate(self.wanted)
        if locked or (self.wanted or 0) != 0 or (self.debouncer.current or 0) != 0:
            return True
        self.lock_timer = None
        return False


def _schedule_once(delay_s, callback):
    ms = max(1, math.ceil(delay_s * 1000)) if delay_s > 0.0 else 0
    return GLib.timeout_add(ms, callback)


def _schedule_periodic(interval_s, callback):
    return GLib.timeout_add_seconds(max(1, int(round(interval_s))), callback)


class Rotator:
    def __init__(self, args):
        self.args = args
        self.bus = Gio.bus_get_sync(Gio.BusType.SESSION if args.session else Gio.BusType.SYSTEM, None)
        self.claimed = False
        self.controller = RotationController(
            apply_fn=lambda t: apply(t, self.args.monitor, self.args.dry_run),
            is_screen_locked=lambda: shell_locked(self.args.dry_run),
            schedule_once=_schedule_once,
            schedule_periodic=_schedule_periodic,
            cancel_timer=GLib.source_remove,
            settle=_env_seconds('OMAMOBILE_AUTOROTATE_SETTLE', SETTLE_SECONDS),
            cooldown=_env_seconds('OMAMOBILE_AUTOROTATE_COOLDOWN', COOLDOWN_SECONDS),
        )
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
        self.controller.cancel_pending()

    def _update_claim(self):
        locked = os.path.exists(lock_path())
        if locked:
            self.controller.cancel_pending()
            if self.claimed:
                self.claimed = not self._call('ReleaseAccelerometer')
                log('rotation locked')
        elif not self.claimed:
            self.claimed = self._call('ClaimAccelerometer')
            if self.claimed:
                self.controller.handle_orientation(self._prop('AccelerometerOrientation'))

    def _changed(self, conn, sender, path, iface, signal_name, params):
        _iface, changed, _ = params.unpack()
        if 'AccelerometerOrientation' in changed and self.claimed:
            self.controller.handle_orientation(changed['AccelerometerOrientation'])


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
