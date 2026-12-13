#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Unit tests for autorotate settle debounce, cooldown, flat cancellation,
lock/rotation-lock cancellation, and zero-idle-timer invariants."""
import os
import sys

sys.path.insert(0, 'lib')
import autorotate  # noqa: E402


class FakeLoop:
    """Deterministic monotonic clock and one-shot / periodic timer scheduler."""

    def __init__(self, start=100.0):
        self.t = float(start)
        self._next_id = 1
        self.timers = {}  # handle -> {due, interval, cb}
        self.schedule_count = 0

    def now(self):
        return self.t

    def schedule_once(self, delay_s, cb):
        handle = self._next_id
        self._next_id += 1
        self.schedule_count += 1
        self.timers[handle] = {'due': self.t + max(0.0, delay_s), 'interval': None, 'cb': cb}
        return handle

    def schedule_periodic(self, interval_s, cb):
        handle = self._next_id
        self._next_id += 1
        self.schedule_count += 1
        self.timers[handle] = {'due': self.t + interval_s, 'interval': interval_s, 'cb': cb}
        return handle

    def cancel(self, handle):
        assert handle in self.timers, f'cancelling non-existent timer {handle}'
        del self.timers[handle]

    def advance(self, dt):
        """Advance virtual time by ``dt`` seconds, firing due timers in order."""
        target = self.t + dt
        eps = 1e-9
        while True:
            due = [(info['due'], h) for h, info in self.timers.items() if info['due'] <= target + eps]
            if not due:
                break
            due.sort()
            fire_at, handle = due[0]
            info = self.timers.pop(handle)
            self.t = max(self.t, fire_at)
            keep = info['cb']()
            if keep and info['interval'] is not None:
                self.timers[handle] = {
                    'due': self.t + info['interval'],
                    'interval': info['interval'],
                    'cb': info['cb'],
                }
        self.t = max(self.t, target)


def make_harness(settle=autorotate.SETTLE_SECONDS, cooldown=autorotate.COOLDOWN_SECONDS):
    loop = FakeLoop(start=100.0)
    applied = []
    logs = []
    state = {'locked': False}

    ctrl = autorotate.RotationController(
        apply_fn=lambda transform: applied.append((round(loop.now(), 6), transform)),
        is_screen_locked=lambda: state['locked'],
        schedule_once=loop.schedule_once,
        schedule_periodic=loop.schedule_periodic,
        cancel_timer=loop.cancel,
        settle=settle,
        cooldown=cooldown,
        now=loop.now,
        log_fn=logs.append,
    )
    return loop, ctrl, applied, logs, state


def settle_portrait(loop, ctrl, applied):
    ctrl.handle_orientation('normal')
    loop.advance(autorotate.SETTLE_SECONDS)
    assert applied == [(100.4, 0)], applied
    assert ctrl.current == 0
    assert not loop.timers, f'expected zero idle timers in portrait, got {loop.timers}'
    # Advance past the initial post-apply cooldown so subsequent tests start at 102.0.
    loop.advance(1.6)
    assert not loop.timers
    applied.clear()


def test_transient_tilt_does_not_rotate():
    loop, ctrl, applied, _, _ = make_harness()
    settle_portrait(loop, ctrl, applied)

    ctrl.handle_orientation('left-up')
    assert ctrl.debouncer.has_pending and len(loop.timers) == 1
    loop.advance(0.25)
    assert applied == []

    # Return to portrait before 0.4 s settle elapses: cancels pending rotation.
    ctrl.handle_orientation('normal')
    assert not ctrl.debouncer.has_pending
    assert not loop.timers, f'timer leaked after returning to portrait: {loop.timers}'
    loop.advance(1.0)
    assert applied == [], f'transient tilt should not rotate: {applied}'
    assert ctrl.current == 0
    assert not loop.timers


def test_undefined_flat_cancels_pending():
    loop, ctrl, applied, _, _ = make_harness()
    settle_portrait(loop, ctrl, applied)

    ctrl.handle_orientation('right-up')
    assert ctrl.debouncer.pending == 3 and len(loop.timers) == 1
    loop.advance(0.2)

    ctrl.handle_orientation('undefined')
    assert not ctrl.debouncer.has_pending
    assert not loop.timers, f'timer leaked after undefined: {loop.timers}'
    loop.advance(1.0)
    assert applied == [], f'undefined should cancel pending rotation: {applied}'
    assert ctrl.current == 0
    assert not loop.timers

    # None / unrecognized orientation also cancels cleanly.
    ctrl.handle_orientation('left-up')
    assert len(loop.timers) == 1
    ctrl.handle_orientation(None)
    assert not loop.timers
    loop.advance(1.0)
    assert applied == []


def test_rapid_180_flip_commits_once_directly():
    loop, ctrl, applied, _, _ = make_harness()
    settle_portrait(loop, ctrl, applied)   # now 102.0

    ctrl.handle_orientation('left-up')     # 90 deg at 102.0 -> due 102.4
    loop.advance(0.2)                      # now 102.2
    assert applied == []

    ctrl.handle_orientation('bottom-up')   # 180 deg at 102.2 -> restarts settle, due 102.6
    loop.advance(0.25)                     # now 102.45 (past original 102.4, before 102.6)
    assert applied == [], f'intermediate 90 deg or early 180 deg committed: {applied}'

    loop.advance(0.15)                     # now 102.6
    assert applied == [(102.6, 2)], f'expected single direct 180 deg commit, got {applied}'
    assert ctrl.current == 2
    assert ctrl.debounce_timer is None


def test_post_apply_cooldown_delays_without_dropping():
    loop, ctrl, applied, _, _ = make_harness()
    settle_portrait(loop, ctrl, applied)   # now 102.0

    # Commit left-up at 102.4 (cooldown runs until 103.15).
    ctrl.handle_orientation('left-up')
    loop.advance(0.4)
    assert applied == [(102.4, 1)], applied
    assert ctrl.debounce_timer is None  # no debounce/cooldown timer while idle

    # Bounce back to portrait 0.1 s after apply (at 102.5):
    # settle finishes at 102.9, cooldown finishes at 103.15 -> must hold until 103.15.
    loop.advance(0.1)  # now 102.5
    ctrl.handle_orientation('normal')
    loop.advance(0.4)  # now 102.9 (settled, still in cooldown)
    assert applied == [(102.4, 1)], f'committed before cooldown expired: {applied}'
    loop.advance(0.24)  # now 103.14 (still 10 ms left in cooldown)
    assert applied == [(102.4, 1)], f'committed 10 ms early: {applied}'
    loop.advance(0.01)  # now 103.15 (cooldown expired)
    assert applied == [(102.4, 1), (103.15, 0)], f'cooldown-held commit missed: {applied}'
    assert ctrl.current == 0
    # Immediately after returning to portrait (even during its 0.75 s cooldown), zero timers are armed.
    assert not loop.timers, f'expected zero timers at idle during cooldown, got {loop.timers}'

    # Changing target during cooldown resets settle properly.
    loop.advance(0.1)  # now 103.25 (cooldown until 103.90)
    ctrl.handle_orientation('left-up')     # due max(103.65, 103.90) = 103.90
    loop.advance(0.45)                     # now 103.70
    ctrl.handle_orientation('right-up')    # due max(104.10, 103.90) = 104.10
    loop.advance(0.35)                     # now 104.05
    assert applied == [(102.4, 1), (103.15, 0)]
    loop.advance(0.05)                     # now 104.10
    assert applied[-1] == (104.1, 3), applied

    # Cancelling a cooldown-held orientation leaves zero debounce timers.
    loop.advance(0.1)  # now 104.20 (cooldown until 104.85)
    ctrl.handle_orientation('normal')      # held until 104.85
    assert ctrl.debounce_timer is not None
    loop.advance(0.2)                      # now 104.40
    ctrl.handle_orientation('undefined')
    assert ctrl.debounce_timer is None
    loop.advance(1.0)
    assert applied[-1] == (104.1, 3)


def test_rotation_lock_cancels_pending_commit():
    loop, ctrl, applied, _, _ = make_harness()
    settle_portrait(loop, ctrl, applied)

    ctrl.handle_orientation('left-up')
    assert ctrl.debouncer.has_pending and len(loop.timers) == 1
    loop.advance(0.2)

    # Rotation lock engaged before settle completes.
    ctrl.cancel_pending()
    assert not ctrl.debouncer.has_pending
    assert not loop.timers, f'timer leaked after rotation-lock cancel: {loop.timers}'
    loop.advance(1.0)
    assert applied == []
    assert ctrl.current == 0


def test_screen_lock_cancels_pending_and_holds_portrait():
    # Case 1: locked while in landscape with another rotation pending.
    loop, ctrl, applied, logs, state = make_harness()
    settle_portrait(loop, ctrl, applied)  # now 102.0

    ctrl.handle_orientation('left-up')
    loop.advance(0.4)  # now 102.4 -> landscape (lock poll armed for 103.4)
    assert applied == [(102.4, 1)]
    assert ctrl.debounce_timer is None and ctrl.lock_timer is not None

    loop.advance(0.8)  # now 103.2 (lock poll due at 103.4)
    ctrl.handle_orientation('right-up')  # pending 3 due at 103.6
    assert ctrl.debounce_timer is not None

    state['locked'] = True
    loop.advance(0.2)  # now 103.4 -> poll_lock sees locked, cancels pending 3, forces portrait
    assert ctrl.debounce_timer is None
    assert not ctrl.debouncer.has_pending
    assert applied == [(102.4, 1), (103.4, 0)], applied
    assert 'portrait while locked' in logs

    # Advance past 103.6: pending 3 must never fire.
    loop.advance(0.5)
    assert applied == [(102.4, 1), (103.4, 0)], applied

    # Unlock: restores the settled landscape orientation (1), not cancelled 3.
    state['locked'] = False
    loop.advance(0.6)  # poll_lock ticks at 104.4
    assert applied == [(102.4, 1), (103.4, 0), (104.4, 1)], applied

    # Case 2: screen locks while in portrait with a landscape rotation pending.
    loop2, ctrl2, applied2, _, state2 = make_harness()
    settle_portrait(loop2, ctrl2, applied2)  # now 102.0

    ctrl2.handle_orientation('left-up')  # due at 102.4
    loop2.advance(0.2)                   # now 102.2
    state2['locked'] = True
    loop2.advance(0.2)                   # now 102.4 -> debounce fires, sees locked, does not rotate
    assert applied2 == [], f'rotated while screen locked: {applied2}'
    assert ctrl2.current == 0
    assert ctrl2.debounce_timer is None
    assert ctrl2.wanted == 1

    # Unlock restores remembered orientation.
    state2['locked'] = False
    loop2.advance(1.0)
    assert applied2 == [(103.4, 1)], applied2

    # Case 3: orientation arrives while already locked -> portrait immediately, no debounce timer.
    loop3, ctrl3, applied3, logs3, state3 = make_harness()
    state3['locked'] = True
    ctrl3.handle_orientation('left-up')
    assert applied3 == [(100.0, 0)], applied3
    assert 'portrait while locked' in logs3
    assert ctrl3.debounce_timer is None
    assert ctrl3.wanted == 1
    state3['locked'] = False
    loop3.advance(1.0)
    assert applied3 == [(100.0, 0), (101.0, 1)], applied3

    # Case 4: unlock + new orientation arriving before poll_lock does not clobber pending target.
    loop4, ctrl4, applied4, _, state4 = make_harness()
    state4['locked'] = True
    ctrl4.handle_orientation('left-up')  # current=0, wanted=1, lock poll at 101.0
    applied4.clear()
    loop4.advance(0.8)                   # now 100.8
    state4['locked'] = False
    ctrl4.handle_orientation('right-up')  # pending 3 due at 101.2
    loop4.advance(0.2)                   # now 101.0 -> poll_lock ticks, must not apply stale 1
    assert applied4 == [], f'poll_lock clobbered pending target: {applied4}'
    loop4.advance(0.2)                   # now 101.2 -> commits 3
    assert applied4 == [(101.2, 3)], applied4


def test_duplicate_reading_and_early_wakeup():
    loop, ctrl, applied, _, _ = make_harness()
    settle_portrait(loop, ctrl, applied)  # now 102.0

    ctrl.handle_orientation('left-up')  # due 102.4
    before = loop.schedule_count
    loop.advance(0.2)  # now 102.2
    ctrl.handle_orientation('left-up')  # duplicate: must not extend deadline or re-arm
    assert loop.schedule_count == before
    assert round(ctrl.debouncer.due_in(), 6) == 0.2

    # Simulate an early timer wakeup 1 ms before pending_due (debouncer and controller).
    d = autorotate.RotationDebouncer(settle=0.4, cooldown=0.75, now=loop.now)
    assert abs(d.feed('left-up', now=10.0) - 0.4) < 1e-9
    target, rem = d.poll(now=10.399)
    assert target is None and abs(rem - 0.001) < 1e-9
    target, rem = d.poll(now=10.4)
    assert target == 1 and rem is None and d.due_in(now=10.4) is None

    # Controller re-arms when the OS timer wakes 1 ms early.
    loop.advance(0.199)  # now 102.399 (1 ms before 102.4)
    early_handle = ctrl.debounce_timer
    early_cb = loop.timers.pop(early_handle)['cb']
    assert early_cb() is False
    assert applied == [], f'committed early at {loop.now()}: {applied}'
    assert ctrl.debounce_timer is not None and ctrl.debounce_timer != early_handle
    loop.advance(0.001)  # now 102.4
    assert applied == [(102.4, 1)], applied
    assert ctrl.debounce_timer is None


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
    test_rotation_lock_cancels_pending_commit()
    test_screen_lock_cancels_pending_and_holds_portrait()
    test_duplicate_reading_and_early_wakeup()
    test_env_seconds_parsing()
    print('autorotate debounce tests ok')
