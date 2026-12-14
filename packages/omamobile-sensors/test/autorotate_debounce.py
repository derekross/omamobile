#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Unit tests for autorotate debounce, refresh-rate preservation, and Rotator subclass compatibility."""
import argparse
import os
import sys
import tempfile
import types
from contextlib import contextmanager

sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..', 'lib'))
import autorotate  # noqa: E402


class FakeClockLoop:
    """Deterministic fake monotonic clock and GLib timer scheduler."""

    def __init__(self, start=100.0):
        self.t = float(start)
        self._next_id = 1
        self.timers = {}  # id -> {'due': float, 'interval': float|None, 'cb': fn}
        self.schedule_count = 0

    def now(self):
        return self.t

    def timeout_add(self, ms, cb):
        hid = self._next_id
        self._next_id += 1
        self.schedule_count += 1
        self.timers[hid] = {'due': self.t + ms / 1000.0, 'interval': None, 'cb': cb}
        return hid

    def timeout_add_seconds(self, seconds, cb):
        hid = self._next_id
        self._next_id += 1
        self.schedule_count += 1
        self.timers[hid] = {'due': self.t + float(seconds), 'interval': float(seconds), 'cb': cb}
        return hid

    def source_remove(self, hid):
        return self.timers.pop(hid, None) is not None

    def advance(self, seconds):
        target = self.t + float(seconds)
        while True:
            due = [(entry['due'], hid) for hid, entry in self.timers.items()
                   if entry['due'] <= target + 1e-9]
            if not due:
                break
            due.sort()
            fire_t, hid = due[0]
            entry = self.timers.pop(hid, None)
            if entry is None:
                continue
            self.t = fire_t
            keep = entry['cb']()
            if keep and entry['interval'] is not None:
                self.timers[hid] = {
                    'due': self.t + entry['interval'],
                    'interval': entry['interval'],
                    'cb': entry['cb'],
                }
        self.t = target


@contextmanager
def make_rotator(cls=autorotate.Rotator, *, settle=0.40, cooldown=0.75, locked=False, lock_file=None):
    loop = FakeClockLoop()
    applied = []
    logs = []
    state = {'locked': locked}

    orig_apply = autorotate.apply
    orig_locked = autorotate.shell_locked
    orig_log = autorotate.log
    orig_lock_path = autorotate.lock_path
    orig_timeout_add = autorotate.GLib.timeout_add
    orig_timeout_add_seconds = autorotate.GLib.timeout_add_seconds
    orig_source_remove = autorotate.GLib.source_remove

    autorotate.apply = lambda t, mon=None, dry=False: applied.append((round(loop.now(), 6), t))
    autorotate.shell_locked = lambda dry=False: state['locked']
    autorotate.log = logs.append
    if lock_file is not None:
        autorotate.lock_path = lambda: lock_file
    autorotate.GLib.timeout_add = loop.timeout_add
    autorotate.GLib.timeout_add_seconds = loop.timeout_add_seconds
    autorotate.GLib.source_remove = loop.source_remove

    try:
        args = argparse.Namespace(monitor=None, dry_run=False, session=True)
        debouncer = autorotate.RotationDebouncer(settle=settle, cooldown=cooldown, now=loop.now)
        rot = cls(args, _connect=False, debouncer=debouncer)
        yield loop, rot, applied, logs, state
    finally:
        autorotate.apply = orig_apply
        autorotate.shell_locked = orig_locked
        autorotate.log = orig_log
        autorotate.lock_path = orig_lock_path
        autorotate.GLib.timeout_add = orig_timeout_add
        autorotate.GLib.timeout_add_seconds = orig_timeout_add_seconds
        autorotate.GLib.source_remove = orig_source_remove


def settle_portrait(loop, rot, applied):
    rot._rotate('normal')
    loop.advance(0.40)
    assert applied == [(100.4, 0)], applied
    applied.clear()
    loop.advance(1.6)  # past cooldown (now 102.0)


def test_transient_tilt_does_not_rotate():
    with make_rotator() as (loop, rot, applied, _, _):
        settle_portrait(loop, rot, applied)
        rot._rotate('left-up')
        assert rot.debounce_poll != 0
        loop.advance(0.25)
        assert applied == []
        rot._rotate('normal')
        assert rot.debounce_poll == 0
        assert not loop.timers
        loop.advance(1.0)
        assert applied == []


def test_undefined_flat_cancels_pending():
    with make_rotator() as (loop, rot, applied, _, _):
        settle_portrait(loop, rot, applied)
        rot._rotate('left-up')
        loop.advance(0.20)
        rot._rotate('undefined')
        assert rot.debouncer.pending is None
        assert rot.debounce_poll == 0
        assert not loop.timers
        loop.advance(1.0)
        assert applied == []


def test_rapid_180_flip_commits_once_directly():
    with make_rotator() as (loop, rot, applied, _, _):
        settle_portrait(loop, rot, applied)
        rot._rotate('left-up')     # due 102.4
        loop.advance(0.15)         # now 102.15
        rot._rotate('bottom-up')   # restarts settle -> due 102.55
        loop.advance(0.25)         # now 102.40 (old deadline)
        assert applied == [], f'committed intermediate 90 deg: {applied}'
        loop.advance(0.15)         # now 102.55
        assert applied == [(102.55, 2)], applied
        assert rot.current == 2
        assert rot.debounce_poll == 0


def test_post_apply_cooldown_delays_without_dropping():
    with make_rotator() as (loop, rot, applied, _, _):
        settle_portrait(loop, rot, applied)  # now 102.0
        rot._rotate('left-up')
        loop.advance(0.40)                   # applied at 102.40; cooldown until 103.15
        assert applied == [(102.4, 1)], applied

        loop.advance(0.10)                   # now 102.50
        rot._rotate('right-up')              # settle at 102.90, cooldown at 103.15
        loop.advance(0.40)                   # now 102.90 -> still held by cooldown
        assert applied == [(102.4, 1)], applied
        loop.advance(0.25)                   # now 103.15 -> commits right-up
        assert applied == [(102.4, 1), (103.15, 3)], applied
        assert rot.debounce_poll == 0


def test_duplicate_reading_and_early_wakeup():
    with make_rotator() as (loop, rot, applied, _, _):
        settle_portrait(loop, rot, applied)  # now 102.0
        rot._rotate('left-up')               # due 102.4
        before = loop.schedule_count
        loop.advance(0.20)                   # now 102.2
        rot._rotate('left-up')               # duplicate must not re-arm or extend
        assert loop.schedule_count == before
        assert round(rot.debouncer.due_in(), 6) == 0.2

        # Simulate OS timer waking 1 ms early.
        loop.advance(0.199)                  # now 102.399
        early_id = rot.debounce_poll
        cb = loop.timers.pop(early_id)['cb']
        assert cb() is False
        assert applied == []
        assert rot.debounce_poll != 0 and rot.debounce_poll != early_id
        loop.advance(0.001)                  # now 102.400
        assert applied == [(102.4, 1)], applied
        assert rot.debounce_poll == 0


def test_rotation_lock_and_vanished_cancel_pending():
    with tempfile.TemporaryDirectory() as d:
        lf = os.path.join(d, 'rotation-lock')
        with make_rotator(lock_file=lf) as (loop, rot, applied, logs, _):
            rot.claimed = True
            rot._call = lambda method: True
            settle_portrait(loop, rot, applied)

            rot._rotate('left-up')
            loop.advance(0.20)
            open(lf, 'w').close()
            rot._update_claim()
            assert rot.debounce_poll == 0
            assert rot.debouncer.pending is None
            assert 'rotation locked' in logs
            loop.advance(1.0)
            assert applied == []

            os.unlink(lf)
            rot._prop = lambda p: 'right-up'
            rot._update_claim()
            assert rot.claimed and rot.debounce_poll != 0
            rot._vanished(None, autorotate.NAME)
            assert not rot.claimed
            assert rot.debounce_poll == 0
            loop.advance(1.0)
            assert applied == []


def test_lock_screen_immediate_portrait_and_restore():
    # Case 1: already in landscape with pending right-up, then screen locks.
    with make_rotator() as (loop, rot, applied, logs, state):
        settle_portrait(loop, rot, applied)
        rot._rotate('left-up')
        loop.advance(0.40)                   # applied 1 at 102.4; lock_poll at 103.4
        assert applied == [(102.4, 1)]
        rot._rotate('right-up')              # pending 3 due at 103.15
        state['locked'] = True
        loop.advance(0.75)                   # at 103.15 debounce fires, sees locked -> immediate portrait
        assert applied == [(102.4, 1), (103.15, 0)], applied
        assert 'portrait while locked' in logs
        assert rot.debounce_poll == 0
        assert rot.wanted == 3
        state['locked'] = False
        loop.advance(1.0)                    # lock_poll fires at 103.4 -> restores 3
        assert applied == [(102.4, 1), (103.15, 0), (103.4, 3)], applied

    # Case 2: orientation arrives while already locked -> immediate portrait, zero debounce.
    with make_rotator(locked=True) as (loop, rot, applied, logs, state):
        rot._rotate('left-up')
        assert applied == [(100.0, 0)], applied
        assert 'portrait while locked' in logs
        assert rot.debounce_poll == 0
        assert rot.wanted == 1
        state['locked'] = False
        loop.advance(1.0)
        assert applied == [(100.0, 0), (101.0, 1)], applied

    # Case 3: unlock + new orientation arriving before lock_poll does not clobber pending.
    with make_rotator(locked=True) as (loop, rot, applied, _, state):
        rot._rotate('left-up')               # current=0, wanted=1, lock_poll at 101.0
        applied.clear()
        loop.advance(0.80)                   # now 100.80
        state['locked'] = False
        rot._rotate('right-up')              # pending 3 due at 101.20
        loop.advance(0.20)                   # now 101.00 -> lock_poll must not apply stale 1
        assert applied == [], f'lock_poll clobbered pending target: {applied}'
        loop.advance(0.20)                   # now 101.20 -> commits 3
        assert applied == [(101.2, 3)], applied

    # Case 4: returning to portrait stops lock_poll (zero idle timers).
    with make_rotator() as (loop, rot, applied, _, _):
        settle_portrait(loop, rot, applied)
        rot._rotate('left-up')
        loop.advance(0.40)
        assert rot.lock_poll != 0
        loop.advance(1.0)
        rot._rotate('normal')
        loop.advance(0.40)
        assert rot.current == 0
        assert rot.lock_poll == 0
        assert rot.debounce_poll == 0
        assert not loop.timers


def test_tablet_rotator_subclass_compatibility():
    """Verify the exact subclass interface used by omamobile-device-gta7litewifi."""
    class TabletRotator(autorotate.Rotator):
        def _held(self):
            return autorotate.shell_locked(self.args.dry_run)

        def _rotate(self, orientation):
            t = autorotate.TRANSFORMS.get(orientation)
            if t is None:
                return
            if self.current is None:
                self.current = 0
            self.wanted = t
            if t == self.current:
                return
            if self._held():
                self._poll_lock()
                return
            self._apply(t)

        def _lock_tick(self):
            if self._held():
                return True
            if self.wanted is not None and self.wanted != self.current:
                self._apply(self.wanted)
            self.lock_poll = 0
            return False

    class FakeParams:
        def __init__(self, orient):
            self.orient = orient

        def unpack(self):
            return (autorotate.NAME, {'AccelerometerOrientation': self.orient}, [])

    with make_rotator(cls=TabletRotator) as (loop, rot, applied, _, state):
        rot.claimed = True
        # Dispatch through base _changed() -> TabletRotator._rotate() -> _apply().
        rot._changed(None, None, None, None, 'PropertiesChanged', FakeParams('left-up'))
        assert rot.current == 1 and rot.wanted == 1
        assert applied == [(100.0, 1)], applied

        # While locked, tablet never forces transform 0; queues wanted and applies on unlock.
        state['locked'] = True
        rot._changed(None, None, None, None, 'PropertiesChanged', FakeParams('right-up'))
        assert rot.current == 1 and rot.wanted == 3
        assert applied == [(100.0, 1)], applied
        assert rot.lock_poll != 0

        loop.advance(1.0)
        assert applied == [(100.0, 1)]  # still locked

        state['locked'] = False
        loop.advance(1.0)
        assert applied == [(100.0, 1), (102.0, 3)], applied
        assert rot.current == 3 and rot.lock_poll == 0
        assert not loop.timers


def test_current_mode_and_apply_preserve_refresh_rate():
    # Turned monitor (width/height swapped) matches exact listed 60 Hz token.
    m60 = {
        'name': 'DSI-1', 'width': 2992, 'height': 1344, 'scale': 3.2,
        'refreshRate': 60.0,
        'availableModes': ['1344x2992@120.00Hz', '1344x2992@60.00Hz'],
    }
    assert autorotate.current_mode(m60) == '1344x2992@60.00'

    m120 = dict(m60, refreshRate=119.98)
    assert autorotate.current_mode(m120) == '1344x2992@120.00'

    # Skips malformed mode strings, falls back to WxH@Hz for unlisted rate, None when unreadable.
    m_odd = {
        'width': 1344, 'height': 2992, 'refreshRate': 60.5,
        'availableModes': ['1344x2992@odd', '2992x1344@60.00Hz', '1344x2992@60.50Hz'],
    }
    assert autorotate.current_mode(m_odd) == '1344x2992@60.50'
    m_unlisted = {'width': 1344, 'height': 2992, 'refreshRate': 90.0, 'availableModes': ['1344x2992@60.00Hz']}
    assert autorotate.current_mode(m_unlisted) == '1344x2992@90.000'
    assert autorotate.current_mode({'width': 1, 'height': 1}) is None

    # apply() uses exact current mode when readable and falls back cleanly to "preferred" when unreadable.
    orig_hyprctl = autorotate.hyprctl
    orig_log = autorotate.log
    calls = []
    mon_json = [None]

    def fake_hyprctl(*args):
        calls.append(args)
        if args == ('-j', 'monitors'):
            return types.SimpleNamespace(returncode=0, stdout=mon_json[0], stderr='')
        return types.SimpleNamespace(returncode=0, stdout='ok', stderr='')

    autorotate.hyprctl = fake_hyprctl
    autorotate.log = lambda msg: None
    try:
        import json
        mon_json[0] = json.dumps([m60])
        autorotate.apply(1)
        eval_call = [c for c in calls if c[0] == 'eval'][-1]
        assert 'mode = "1344x2992@60.00"' in eval_call[1], eval_call
        assert 'transform = 1' in eval_call[1], eval_call

        calls.clear()
        mon_json[0] = json.dumps([{'name': 'DSI-1', 'scale': 2.0}])
        autorotate.apply(2)
        eval_call = [c for c in calls if c[0] == 'eval'][-1]
        assert 'mode = "preferred"' in eval_call[1], eval_call
        assert 'transform = 2' in eval_call[1], eval_call
    finally:
        autorotate.hyprctl = orig_hyprctl
        autorotate.log = orig_log


def test_env_seconds_parsing():
    key = 'OMAMOBILE_AUTOROTATE_SETTLE'
    old = os.environ.pop(key, None)
    try:
        assert autorotate._env_seconds(key, 0.4) == 0.4
        os.environ[key] = '0.25'
        assert autorotate._env_seconds(key, 0.4) == 0.25
        os.environ[key] = '0'
        assert autorotate._env_seconds(key, 0.4) == 0.0
        for bad in ('', '-1', 'abc', 'nan', 'inf', '-inf'):
            os.environ[key] = bad
            assert autorotate._env_seconds(key, 0.4) == 0.4, bad
    finally:
        if old is None:
            os.environ.pop(key, None)
        else:
            os.environ[key] = old


if __name__ == '__main__':
    test_transient_tilt_does_not_rotate()
    test_undefined_flat_cancels_pending()
    test_rapid_180_flip_commits_once_directly()
    test_post_apply_cooldown_delays_without_dropping()
    test_duplicate_reading_and_early_wakeup()
    test_rotation_lock_and_vanished_cancel_pending()
    test_lock_screen_immediate_portrait_and_restore()
    test_tablet_rotator_subclass_compatibility()
    test_current_mode_and_apply_preserve_refresh_rate()
    test_env_seconds_parsing()
    print('autorotate debounce tests ok')
